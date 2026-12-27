pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Window
import QtWebChannel
import QtWebEngine
import ClothboundCore
import "../audio"
import "../components"

import "../components/Icons.js" as Icons
import "../components/Themes.js" as Themes
import "../components/Ui.js" as Ui

// Reading a book: the page edge to edge in the reading theme, a quiet
// running head and folio, and everything else one key away. The page itself
// is the web surface (reader.html), driven through `clothbound`.
FocusScope {
    id: view

    property var hostWindow: null
    property var toastHost: null
    property var settings: null
    property var onboardingSettings: null
    property bool modalOpen: false

    Accessible.role: Accessible.Pane
    Accessible.name: AppReader.title !== "" ? AppReader.title : qsTr("Book reader")

    // Effective appearance: either this book's custom override (stored in
    // book_settings) or the global reading defaults.
    QtObject {
        id: activeSettings
        function base(key, fallback) {
            return view.settings && view.settings[key] !== undefined ? view.settings[key] : fallback
        }
        function pick(key, fallback) {
            return AppReader.bookAppearanceOverride && AppReader.bookAppearance[key] !== undefined
                ? AppReader.bookAppearance[key] : fallback
        }
        readonly property string theme: String(pick("theme", base("theme", "paper")))
        readonly property string font: String(pick("font", base("font", "Literata")))
        readonly property real fontScale: Number(pick("fontScale", base("fontScale", 1.15)))
        readonly property int fontWeight: Math.round(Number(pick("fontWeight", AppReader.fontWeight)))
        readonly property real lineHeight: Number(pick("lineHeight", base("lineHeight", 1.62)))
        readonly property real paragraphSpacing: Number(pick("paragraphSpacing", AppReader.paragraphSpacing))
        readonly property string margins: String(pick("margins", base("margins", "normal")))
        readonly property bool justify: !!pick("justify", base("justify", true))
        readonly property bool hyphenate: !!pick("hyphenate", base("hyphenate", true))
        readonly property bool dropCap: !!pick("dropCap", base("dropCap", true))
        readonly property string layout: String(pick("layout", base("layout", "auto")))
        readonly property bool animate: !!pick("animate", base("animate", true))
        readonly property bool pageTurnSound: !!base("pageTurnSound", true)
        readonly property bool publisher: !!pick("publisher", base("publisher", false))
        readonly property bool pdfCrop: !!pick("pdfCrop", base("pdfCrop", true))
        readonly property bool pdfOriginalColors: !!pick("pdfOriginalColors", base("pdfOriginalColors", false))
        readonly property string pdfFit: String(pick("pdfFit", base("pdfFit", "page") || "page"))
    }

    readonly property var look: Themes.palette(activeSettings.theme, AppTheme)
    // For driving the panels from outside (CommandPalette and tests).
    readonly property alias contents: panels.contents
    readonly property alias contentsPanel: panels.contents
    readonly property alias appearance: panels.appearance
    readonly property alias appearancePanel: panels.appearance
    readonly property alias goToBox: panels.goTo
    readonly property alias voicePanel: panels.voicePanel
    readonly property alias searchBar: panels.searchBar
    readonly property alias pageMenu: menus.pageMenu
    readonly property alias citeMenu: menus.citeMenu
    readonly property alias readerMore: menus.readerMore
    readonly property alias listenOffer: readerChrome.listenOffer
    // The words selected on the page, as the page last said ({} for none).
    property var selection: ({})
    property var lastCompanionTarget: null
    readonly property alias marksPanel: panels.marksPanel
    readonly property alias companionPanel: panels.companionPanel
    readonly property alias noteEditor: panels.noteEditor
    readonly property PdfSurface pdfSurface: pdfLoader.item as PdfSurface
    readonly property alias listenBar: listenBar

    readonly property bool hostVisible: view.hostWindow ? !!view.hostWindow.visible : true
    readonly property bool hostMinimized: view.hostWindow ? (view.hostWindow.visibility === Window.Minimized) : false
    readonly property bool typing: view.hostWindow ? !!view.hostWindow.typing : false
    readonly property var onboardingTips: (view.onboardingSettings && view.onboardingSettings.tips) ? view.onboardingSettings.tips : []

    // Companion docks beside the page on wide screens without a blocking scrim (04_companion).
    // PDFs track the drawer's slideProgress smoothly on the GPU (deferring crisp re-raster
    // until settled); EPUBs glide via zero-reflow GPU translation and commit one clean
    // WebEngine reflow on settle so neither surface snaps robotically.
    readonly property bool companionDocked: companionPanel.settledOpen && view.width >= 860
    readonly property bool companionSliding: companionPanel.sliding && view.width >= 860
    readonly property bool companionResizing: companionPanel.resizing
    readonly property bool panelResizing: companionResizing || contents.resizing
                                          || marksPanel.resizing || appearance.resizing
    readonly property real companionTargetWidth: view.width >= 860
                                                 ? Math.max(0, Math.min(Math.max(0, view.width - 320), companionPanel.width))
                                                 : 0
    readonly property real companionLiveDockWidth: companionTargetWidth * companionPanel.slideProgress
    readonly property real companionDockWidth: companionDocked ? companionTargetWidth : 0
    readonly property bool modalPanelOpen: contents.open || appearance.open || goToBox.open || voicePanel.open || searchBar.editing
                                           || marksPanel.open || noteEditor.open || (companionPanel.open && view.width < 860)
    readonly property bool panelOpen: contents.open || appearance.open || goToBox.open || voicePanel.open || searchBar.editing
                                     || marksPanel.open || noteEditor.open || companionPanel.open
    property bool chromeShown: false
    property bool surfaceReady: false
    property bool listening: false
    property bool pendingStartListening: false
    property bool jumpPillVisible: false
    property string jumpPillLabel: ""
    property string pendingExternalUrl: ""
    property string lastFoundKey: ""
    readonly property bool firstBookTipsActive: onboardingTips.indexOf("keys") < 0 && AppReader.open && !view.epubLoading
                                                && !view.panelOpen && !AppNarration.active
    readonly property var firstBookTipsModel: view.pdf
        ? [{ key: "← →", what: qsTr("Turn") },
           { key: "P", what: qsTr("Listen") },
           { key: "C", what: qsTr("Ask") },
           { key: "X", what: qsTr("Snip") },
           { key: "Ctrl K", what: qsTr("Find") }]
        : [{ key: "← →", what: qsTr("Turn") },
           { key: "P", what: qsTr("Listen") },
           { key: "C", what: qsTr("Ask") },
           { key: "Ctrl K", what: qsTr("Find") },
           { key: "?", what: qsTr("All keys") }]
    readonly property real footerInset: Math.max(24, Math.min(144, Math.round(readingStage.width * 0.1125)))

    signal closeRequested()
    signal showSettingsRequested(string tab)
    signal listenInBackgroundRequested()

    function showToast(message, actionText, callback) {
        if (!view.toastHost || typeof view.toastHost.show !== "function")
            return
        if (actionText && actionText !== "")
            view.toastHost.show(message, actionText, callback)
        else
            view.toastHost.show(message)
    }
    function showTip(id, text, hint) {
        if (view.hostWindow && typeof view.hostWindow.tip === "function")
            view.hostWindow.tip(id, text, hint)
    }
    function isDescendantOf(item, ancestor) {
        let cur = item
        while (cur) {
            if (cur === ancestor)
                return true
            cur = cur.parent
        }
        return false
    }
    readonly property Item focusedItem: Window.activeFocusItem
    readonly property bool chromeFocused: focusedItem !== null && (
        isDescendantOf(focusedItem, readerChrome.chromeItem) || isDescendantOf(focusedItem, readerChrome.bottomFooterItem)
        || isDescendantOf(focusedItem, readerChrome.jumpPillItem) || isDescendantOf(focusedItem, readerChrome.followVoicePillItem)
        || isDescendantOf(focusedItem, readerChrome.keysStripItem)
    )
    readonly property bool readingViewportFocused: {
        if (panelOpen || modalOpen || typing || lightbox.open || listenOffer.open
            || (pdf && pdfSurface && (pdfSurface.snipMode || pdfSurface.peekOpen)))
            return false
        if (chromeFocused)
            return false
        if (focusedItem === null || focusedItem === view || focusedItem === readingStage)
            return true
        if (pdf)
            return pdfSurface !== null && isDescendantOf(focusedItem, pdfSurface)
        return web !== null && isDescendantOf(focusedItem, web)
    }
    onChromeShownChanged: {
        if (!chromeShown && chromeFocused)
            focusPage()
    }
    onChromeFocusedChanged: {
        if (!chromeFocused && chromeShown)
            chromeTimer.restart()
    }
    onCompanionDockedChanged: styleTimer.restart()

    // The reading theme as the palette of every panel, menu and control in
    // the reader (the roles are in src/style/Clothbound/README.md).
    palette.window: look.bg
    palette.windowText: look.fg
    palette.base: Ui.tint(look.fg, 0.06)
    palette.alternateBase: Ui.tint(look.fg, 0.10)
    palette.text: look.fg
    palette.placeholderText: Ui.mix(look.fg, look.bg, 0.45)
    palette.button: Ui.tint(look.fg, 0.06)
    palette.buttonText: look.fg
    palette.mid: look.muted
    palette.midlight: Ui.tint(look.fg, 0.10)
    palette.dark: Ui.tint(look.fg, 0.14)
    palette.light: look.popover
    palette.shadow: look.dark ? "#73000000" : "#26000000"
    palette.highlight: look.link
    palette.highlightedText: Ui.readableOn(look.link)
    palette.link: look.link
    palette.linkVisited: Ui.tint(look.link, 0.16)
    palette.toolTipBase: look.popover
    palette.toolTipText: look.fg

    readonly property bool pdf: AppReader.format === "pdf"
    readonly property bool epubLoading: !pdf && AppReader.open && (!surfaceReady || AppReader.relocationSeq === 0)
    // WebEngine is only instantiated once an EPUB is opened, so PDF-only
    // sessions don't pay Chromium's memory cost.
    property bool webNeeded: false
    property bool epubSurfaceOpen: false
    property bool epubClosing: false
    readonly property ReaderWebSurface web: webLoader.item as ReaderWebSurface

    function snapshotAppearance() {
        return {
            theme: activeSettings.theme,
            font: activeSettings.font,
            fontScale: activeSettings.fontScale,
            fontWeight: activeSettings.fontWeight,
            lineHeight: activeSettings.lineHeight,
            paragraphSpacing: activeSettings.paragraphSpacing,
            margins: activeSettings.margins,
            justify: activeSettings.justify,
            hyphenate: activeSettings.hyphenate,
            dropCap: activeSettings.dropCap,
            layout: activeSettings.layout,
            animate: activeSettings.animate,
            publisher: activeSettings.publisher,
            pdfCrop: activeSettings.pdfCrop,
            pdfOriginalColors: activeSettings.pdfOriginalColors,
            pdfFit: activeSettings.pdfFit,
        }
    }
    function setAppearance(key, value) {
        if (key === "pageTurnSound") {
            if (view.settings)
                view.settings.pageTurnSound = value
            return
        }
        if (AppReader.bookAppearanceOverride) {
            const next = view.snapshotAppearance()
            next[key] = value
            AppReader.saveBookAppearance(next)
            return
        }
        if (key === "fontWeight")
            AppReader.fontWeight = value
        else if (key === "paragraphSpacing")
            AppReader.paragraphSpacing = value
        else if (view.settings)
            view.settings[key] = value
    }
    function setBookOverride(enabled) {
        if (enabled)
            AppReader.saveBookAppearance(view.snapshotAppearance())
        else
            AppReader.clearBookAppearance()
    }

    Component.onCompleted: {
        if (AppReader.open) {
            if (view.pdf)
                view.openBook()
            else
                view.webNeeded = true
        }
    }

    // Typed surface dispatch: directly invokes PdfSurface methods for PDFs
    // (zero dynamic eval / string substitution) and runs JavaScript on the
    // WebEngine surface for EPUBs.
    function runWebJs(code, callback) {
        if (!view.web)
            return
        if (callback)
            view.web.runJavaScript(code, callback)
        else
            view.web.runJavaScript(code)
    }
    function surfaceOpen(manifest, position, styleObj) {
        if (view.pdf) { if (view.pdfSurface) view.pdfSurface.open(manifest, position, styleObj); return }
        view.runWebJs("clothbound.open(" + JSON.stringify(manifest) + "," + JSON.stringify(position) + "," + JSON.stringify(styleObj) + ")")
    }
    function surfaceSetStyle(styleObj) {
        if (view.pdf) { if (view.pdfSurface) view.pdfSurface.setStyle(styleObj); return }
        view.runWebJs("clothbound.setStyle(" + JSON.stringify(styleObj) + ")")
    }
    function surfaceNext() { if (view.pdf) { if (view.pdfSurface) view.pdfSurface.next() } else view.runWebJs("clothbound.next()") }
    function surfacePrev() { if (view.pdf) { if (view.pdfSurface) view.pdfSurface.prev() } else view.runWebJs("clothbound.prev()") }
    function surfaceNextChapter() { if (view.pdf) { if (view.pdfSurface) view.pdfSurface.nextChapter() } else view.runWebJs("clothbound.nextChapter()") }
    function surfacePrevChapter() { if (view.pdf) { if (view.pdfSurface) view.pdfSurface.prevChapter() } else view.runWebJs("clothbound.prevChapter()") }
    function surfaceBack() { if (view.pdf) { if (view.pdfSurface) view.pdfSurface.back() } else view.runWebJs("clothbound.back()") }
    function surfaceForward() { if (view.pdf) { if (view.pdfSurface) view.pdfSurface.forward() } else view.runWebJs("clothbound.forward()") }
    function surfaceGoTo(target) {
        if (view.pdf) { if (view.pdfSurface) view.pdfSurface.goTo(target); return }
        view.runWebJs("clothbound.goTo(" + JSON.stringify(target) + ")")
    }
    function surfaceClearSelection() { if (view.pdf) { if (view.pdfSurface) view.pdfSurface.clearSelection() } else view.runWebJs("clothbound.clearSelection()") }
    function surfaceEscape(callback) {
        if (view.pdf) { if (callback) callback(view.pdfSurface ? !!view.pdfSurface.dismiss() : false); return }
        view.runWebJs("clothbound.escape()", callback)
    }
    function surfaceFound(hits, currentHit) {
        if (view.pdf) { if (view.pdfSurface) view.pdfSurface.found(hits, currentHit); return }
        view.runWebJs("clothbound.found(" + JSON.stringify(hits) + "," + JSON.stringify(currentHit) + ")")
    }
    function surfaceGoToAndFound(target, hits, currentHit) {
        if (view.pdf) { if (view.pdfSurface) { view.pdfSurface.goTo(target); view.pdfSurface.found(hits, currentHit) } return }
        view.runWebJs("clothbound.goToAndFound(" + JSON.stringify(target) + "," + JSON.stringify(hits) + ","
                      + JSON.stringify(currentHit) + "," + Number(AppReader.manifest.session || 0) + ")")
    }
    function surfaceMarks(highlights) {
        if (view.pdf) { if (view.pdfSurface) view.pdfSurface.setMarks(); return }
        view.runWebJs("clothbound.marks(" + JSON.stringify(highlights) + ")")
    }
    function surfaceSpeak(start, end, follow, chapter) {
        if (view.pdf) { if (view.pdfSurface) view.pdfSurface.speak(start, end, !!follow); return }
        const ch = chapter !== undefined && chapter !== null ? Number(chapter) : Number(AppReader.chapter)
        view.runWebJs("clothbound.speak(" + Number(start) + "," + Number(end) + "," + (!!follow)
                      + "," + ch + "," + Number(AppReader.manifest.session || 0) + ")")
    }
    function surfaceGoToAndSpeak(target, start, end, follow) {
        if (view.pdf) { if (view.pdfSurface) { view.pdfSurface.goTo(target); view.pdfSurface.speak(start, end, !!follow) } return }
        const ch = target && target.chapter !== undefined ? Number(target.chapter) : Number(AppReader.chapter)
        view.runWebJs("clothbound.goToAndSpeak(" + JSON.stringify(target) + "," + ch + ","
                      + Number(start) + "," + Number(end) + "," + (!!follow) + ","
                      + Number(AppReader.manifest.session || 0) + ")")
    }
    function surfaceHighlight(name, spans) {
        if (view.pdf) { if (view.pdfSurface) view.pdfSurface.highlight(name, spans); return }
        view.runWebJs("clothbound.highlight(" + JSON.stringify(name) + "," + JSON.stringify(spans) + ")")
    }
    function surfaceRequestSpeakable(chapter) {
        if (view.pdf) { if (view.pdfSurface) view.pdfSurface.requestSpeakable(chapter); return }
        view.runWebJs("clothbound.requestSpeakable(" + Number(chapter) + ")")
    }
    function surfaceListeningStart(callback) {
        if (view.pdf) { if (callback) callback(view.pdfSurface ? view.pdfSurface.listeningStart() : null); return }
        view.runWebJs("JSON.stringify(clothbound.listeningStart())", function(result) {
            if (callback)
                callback(JSON.parse(result || "null"))
        })
    }
    function surfaceSampleText(callback) {
        if (view.pdf) { if (callback) callback(view.pdfSurface ? view.pdfSurface.sampleText() : ""); return }
        view.runWebJs("clothbound.sampleText()", callback)
    }
    // Compatibility entry point for external callers (e.g. Main.qml's citation
    // highlight jump): dispatches safely to typed PDF methods without eval.
    function js(code, callback) {
        if (!view.pdf) {
            view.runWebJs(code, callback)
            return
        }
        if (!view.pdfSurface)
            return
        const m = /^clothbound\.([A-Za-z]+)\(([\s\S]*)\)$/.exec(String(code || "").trim())
        if (!m)
            return
        let args = []
        const rawArgs = m[2].trim()
        if (rawArgs !== "") {
            try {
                args = JSON.parse("[" + rawArgs + "]")
            } catch (e) {
                return
            }
        }
        let result
        switch (m[1]) {
        case "open": result = view.pdfSurface.open(args[0], args[1], args[2]); break
        case "setStyle": result = view.pdfSurface.setStyle(args[0]); break
        case "next": result = view.pdfSurface.next(); break
        case "prev": result = view.pdfSurface.prev(); break
        case "nextChapter": result = view.pdfSurface.nextChapter(); break
        case "prevChapter": result = view.pdfSurface.prevChapter(); break
        case "back": result = view.pdfSurface.back(); break
        case "forward": result = view.pdfSurface.forward(); break
        case "goTo": result = view.pdfSurface.goTo(args[0]); break
        case "clearSelection": result = view.pdfSurface.clearSelection(); break
        case "escape": result = view.pdfSurface.dismiss(); break
        case "found": result = view.pdfSurface.found(args[0], args[1]); break
        case "marks": result = view.pdfSurface.setMarks(); break
        case "speak": result = view.pdfSurface.speak(args[0], args[1], args[2]); break
        case "highlight": result = view.pdfSurface.highlight(args[0], args[1]); break
        case "requestSpeakable": result = view.pdfSurface.requestSpeakable(args[0]); break
        case "listeningStart": result = view.pdfSurface.listeningStart(); break
        case "sampleText": result = view.pdfSurface.sampleText(); break
        default: return
        }
        if (callback)
            callback(result)
    }
    function style() {
        const margins = { narrow: [0.055, 36], normal: [0.1125, 30.5], wide: [0.155, 26] }[activeSettings.margins] || [0.1125, 30.5]
        const stageH = readingStage.height > 0 ? readingStage.height : view.height
        const topMargin = AppNarration.active
            ? Math.max(68, Math.min(92, Math.round(stageH * 0.115)))
            : Math.max(60, Math.min(92, Math.round(stageH * 0.115)))
        const baseBottomMargin = Math.max(76, Math.min(108, Math.round(stageH * 0.13)))
        // Reserve +44 px bottom clearance while listening so the bottom line
        // of every page sits comfortably above the resting 44 px floating pill.
        const bottomMargin = AppNarration.active
            ? Math.max(106, baseBottomMargin + 44)
            : baseBottomMargin
        return {
            theme: view.look,
            font: activeSettings.font,
            fontScale: activeSettings.fontScale,
            fontWeight: activeSettings.fontWeight,
            lineHeight: activeSettings.lineHeight,
            paragraphSpacing: activeSettings.paragraphSpacing,
            margin: margins[0],
            measure: margins[1],
            justify: activeSettings.justify,
            hyphenate: activeSettings.hyphenate,
            dropCap: activeSettings.dropCap,
            layout: activeSettings.layout,
            singleColumn: view.companionDocked,
            animate: activeSettings.animate,
            reducedMotion: AppTheme.reducedMotion,
            publisher: activeSettings.publisher,
            pdfCrop: activeSettings.pdfCrop,
            pdfOriginalColors: activeSettings.pdfOriginalColors,
            pdfFit: activeSettings.pdfFit,
            marginTop: topMargin,
            // Room for the bottom footer or the floating slim listening pill.
            marginBottom: bottomMargin,
            radius: AppTheme.radius,
            listening: AppNarration.active,
            strings: { goToNote: qsTr("Go to note"), listenFromHere: qsTr("Listen from here") },
        }
    }
    function closeWebSurface() {
        if (!view.epubSurfaceOpen)
            return
        view.epubSurfaceOpen = false
        if (view.surfaceReady && view.web) {
            view.epubClosing = true
            view.web.updateLifecycleState()
            view.web.runJavaScript("clothbound.close()", function() {
                view.epubClosing = false
                if (view.web)
                    view.web.updateLifecycleState()
            })
        }
    }
    function confirmExternalLink() {
        const url = view.pendingExternalUrl
        if (url === "")
            return
        view.pendingExternalUrl = ""
        view.showToast(qsTr("Opening %1 in your browser").arg(url.replace(/^https?:\/\//, "").split("/")[0]))
        Qt.openUrlExternally(url)
        view.focusPage()
    }
    function cancelExternalLink() {
        if (view.pendingExternalUrl === "")
            return
        view.pendingExternalUrl = ""
        view.focusPage()
    }
    function openBook() {
        if (!AppReader.open)
            return
        view.clearSurfaceNudge()
        AppSurfaceWatcher.resetSurfaceNudgeCooldown()
        view.pendingStartListening = false
        view.pendingExternalUrl = ""
        view.lastFoundKey = ""
        listenOffer.close()
        menus.closeAll()
        selectionBar.visible = false
        view.selection = ({})
        view.lastCompanionTarget = null
        view.decoratedChapter = -1
        view.jumpPillVisible = false
        lightbox.close()
        if (view.pdfSurface) {
            view.pdfSurface.cancelSnip()
            view.pdfSurface.closePeek()
            view.pdfSurface.clearSelection()
        }
        if (view.pdf) {
            view.closeWebSurface()
        } else {
            view.epubClosing = false
            view.webNeeded = true
            if (view.web)
                view.web.updateLifecycleState()
            if (!view.surfaceReady)
                return
            view.epubSurfaceOpen = true
        }
        view.surfaceOpen(AppReader.manifest, AppReader.startPosition, view.style())
    }
    function closeBook() {
        view.clearSurfaceNudge()
        AppSurfaceWatcher.resetSurfaceNudgeCooldown()
        refreshTimer.stop()
        refreshLater.stop()
        view.pendingStartListening = false
        view.pendingExternalUrl = ""
        view.lastFoundKey = ""
        listenOffer.close()
        menus.closeAll()
        view.closePanels()
        if (searchBar.open)
            searchBar.close()
        lightbox.close()
        if (view.pdfSurface) {
            view.pdfSurface.cancelSnip()
            view.pdfSurface.closePeek()
            view.pdfSurface.clearSelection()
        }
        view.jumpPillVisible = false
        selectionBar.visible = false
        view.selection = ({})
        view.lastCompanionTarget = null
        view.decoratedChapter = -1
        view.closeWebSurface()
    }
    // Dismiss transient reader overlays when stepping back to the Library while
    // audio continues playing, keeping the book and WebEngine surface alive.
    function leaveForLibrary() {
        view.pendingExternalUrl = ""
        listenOffer.close()
        menus.closeAll()
        view.closePanels()
        if (searchBar.open)
            searchBar.close()
        lightbox.close()
        if (view.pdfSurface) {
            view.pdfSurface.cancelSnip()
            view.pdfSurface.closePeek()
            view.pdfSurface.clearSelection()
        }
        view.chromeShown = false
        selectionBar.visible = false
        view.selection = ({})
    }
    function toggleSnipMode() {
        if (!view.pdf || !AppReader.open || !view.pdfSurface)
            return
        const next = !view.pdfSurface.snipMode
        if (next) {
            selectionBar.visible = false
            view.chromeShown = false
        }
        view.pdfSurface.snipMode = next
        if (!next)
            view.focusPage()
    }
    function copyCitation(style) {
        const text = AppReader.formatCitation(style)
        if (text === "")
            return
        AppReader.copyText(text)
        view.showToast(style === "bibtex" ? qsTr("Copied BibTeX") : qsTr("Copied APA"))
    }
    // Turning pages by hand while listening leaves the voice where it is;
    // "Back to the voice" brings the page back to it.
    function leaveVoice() {
        if (AppNarration.active)
            AppNarration.following = false
    }
    function next() { view.leaveVoice(); view.surfaceNext() }
    function prev() { view.leaveVoice(); view.surfacePrev() }
    function pageStep(dir) {
        view.leaveVoice()
        if (view.pdf) {
            if (view.pdfSurface)
                view.pdfSurface.pageStep(dir)
        } else {
            dir > 0 ? view.surfaceNext() : view.surfacePrev()
        }
    }
    function scrollVertical(dir) {
        if (view.pdf && view.pdfSurface)
            view.pdfSurface.scrollVertical(dir)
    }
    function nextChapter() { view.leaveVoice(); view.surfaceNextChapter() }
    function prevChapter() { view.leaveVoice(); view.surfacePrevChapter() }
    function back() { view.leaveVoice(); view.jumpPillVisible = false; view.surfaceBack() }
    function forward() { view.leaveVoice(); view.jumpPillVisible = false; view.surfaceForward() }
    function goTo(target) { view.leaveVoice(); view.surfaceGoTo(target) }

    // Cross-branch seam (ContinueShelf / VoicePanel): start reading aloud from
    // the current page, deferring cleanly if the EPUB surface is still loading.
    function startListening() {
        if (AppNarration.active) {
            if (!AppNarration.playing)
                AppNarration.resume()
            return
        }
        if (!view.pdf && (!view.surfaceReady || AppReader.relocationSeq === 0)) {
            view.pendingStartListening = true
            return
        }
        view.pendingStartListening = false
        view.surfaceListeningStart(function(place) {
            if (place)
                AppNarration.start(place.chapter, place.offset)
            else if (AppReader.open)
                AppNarration.start(AppReader.chapter, AppReader.pageStart)
        })
    }

    // Listening starts from the top of the page in view, or stops if active.
    function listen() {
        if (AppNarration.active) {
            AppNarration.stop()
            return
        }
        view.startListening()
    }
    // Keys and the mouse go back to the page when what was open closes.
    function focusPage() {
        if (view.pdf) {
            if (view.pdfSurface)
                view.pdfSurface.forceActiveFocus()
            return
        }
        if (!view.modalPanelOpen && view.web)
            view.web.forceActiveFocus()
    }
    function closePanels() {
        contents.close()
        appearance.close()
        goToBox.close()
        voicePanel.close()
        marksPanel.close()
        companionPanel.close()
        noteEditor.close()
        if (searchBar.editing)
            searchBar.close()
        if (view.pdf) {
            if (view.pdfSurface)
                view.pdfSurface.forceActiveFocus()
        } else if (view.web) {
            view.web.forceActiveFocus()
        }
    }
    function dismiss() {
        if (view.pendingExternalUrl !== "") {
            view.cancelExternalLink()
            return
        }
        if (lightbox.open) {
            lightbox.close()
            view.focusPage()
            return
        }
        // Close ListenOffer on Esc without cancelling an active voice download.
        if (listenOffer.open) {
            listenOffer.close()
            view.focusPage()
            return
        }
        if (view.pdf && view.pdfSurface && view.pdfSurface.snipMode) {
            view.pdfSurface.cancelSnip()
            view.focusPage()
            return
        }
        if (view.pdf && view.pdfSurface && view.pdfSurface.peekOpen) {
            view.pdfSurface.closePeek()
            view.focusPage()
            return
        }
        if (view.panelOpen) {
            view.closePanels()
            return
        }
        if (selectionBar.visible) {
            selectionBar.visible = false
            view.surfaceClearSelection()
            return
        }
        if (searchBar.open) {
            searchBar.close()
            return
        }
        if (view.chromeFocused) {
            view.chromeShown = false
            view.focusPage()
            return
        }
        view.surfaceEscape(function(closed) {
            if (!closed)
                view.closeRequested()
        })
    }
    function cycleTheme() {
        const order = Themes.order
        const nextTheme = order[(order.indexOf(activeSettings.theme) + 1) % order.length]
        view.setAppearance("theme", nextTheme)
        view.showToast(qsTr("%1 theme").arg(Themes.name(nextTheme, AppTheme.omarchyAvailable)))
    }
    function setPdfFit(mode, announce) {
        if (!view.pdf)
            return
        const normalized = (mode === "width" || mode === "actual") ? mode : "page"
        view.setAppearance("pdfFit", normalized)
        if (view.pdfSurface)
            view.pdfSurface.setFitMode(normalized)
        if (normalized !== "page" && !view.panelOpen)
            view.chromeShown = false
        if (announce) {
            const label = normalized === "width" ? qsTr("Fit to width")
                        : normalized === "actual" ? qsTr("Actual size")
                        : qsTr("Fit to page")
            view.showToast(label)
        }
    }
    function resize(step) {
        if (view.pendingExternalUrl !== "") {
            view.cancelExternalLink()
            return
        }
        if (lightbox.open) {
            lightbox.setZoom(step === 0 ? 1.0 : lightbox.zoom * (step > 0 ? 1.25 : 1 / 1.25))
            return
        }
        // A PDF's text is its pages: 0 fits the whole page, +/− zoom smoothly
        // from the current fit scale.
        if (view.pdf) {
            if (step === 0) {
                view.setPdfFit("page", !view.panelOpen)
            } else if (view.pdfSurface) {
                view.pdfSurface.nudgeZoom(step > 0 ? 1.15 : 1 / 1.15)
                if (view.pdfSurface.zoomedIn && !view.panelOpen)
                    view.chromeShown = false
            }
            return
        }
        view.setAppearance("fontScale", step === 0 ? 1.15 : Math.max(0.7, Math.min(2.0, Math.round((activeSettings.fontScale + step) * 100) / 100)))
    }
    function showContents() {
        appearance.close()
        voicePanel.close()
        marksPanel.close()
        companionPanel.close()
        contents.show()
    }
    function showAppearance() {
        contents.close()
        voicePanel.close()
        marksPanel.close()
        companionPanel.close()
        appearance.show()
    }
    // Search hits on the page: all of them in the chapter shown, and the one
    // gone to.
    property int foundChapter: -1
    function foundKeyFor(chapter, hits, current) {
        const len = hits ? hits.length : 0
        const span = len > 0 ? (hits[0].start + ":" + hits[len - 1].end) : ""
        const cur = current ? (current.chapter + ":" + current.start + ":" + current.end) : ""
        return chapter + "|" + len + "|" + span + "|" + cur
    }
    function markFound(force) {
        if ((!view.surfaceReady && !view.pdf) || !AppReader.open)
            return
        const chapter = AppReader.chapter
        const hits = AppBookSearch.inChapter(chapter)
        const hit = AppBookSearch.current >= 0 ? AppBookSearch.results[AppBookSearch.current] : null
        const current = hit && (hit.chapter === chapter || view.pdf)
                        ? { chapter: hit.chapter, start: hit.start, end: hit.end } : null
        const key = view.foundKeyFor(chapter, hits, current)
        if (!force && key === view.lastFoundKey)
            return
        view.lastFoundKey = key
        view.foundChapter = chapter
        view.surfaceFound(hits, current)
    }
    function showFound(hit) {
        view.leaveVoice()
        const hits = AppBookSearch.inChapter(hit.chapter)
        const cur = { chapter: hit.chapter, start: hit.start, end: hit.end }
        view.surfaceGoToAndFound({ chapter: hit.chapter, offset: hit.start, instant: true }, hits, cur)
        view.foundChapter = hit.chapter
        view.lastFoundKey = view.foundKeyFor(hit.chapter, hits, cur)
    }
    Connections {
        target: AppBookSearch
        function onChanged() { view.markFound(false) }
    }
    // Highlights and search hits are drawn on each chapter as it's shown.
    property int decoratedChapter: -1
    function decorate() {
        if ((view.pdf || (view.surfaceReady && AppReader.relocationSeq > 0)) && AppReader.open)
            view.surfaceMarks(AppMarks.highlightsIn(AppReader.chapter))
    }
    Connections {
        target: AppReader
        function onLocationChanged() {
            selectionBar.visible = false
            // Skip Reader::openBook()'s synchronous pre-load signal on EPUBs so
            // opening-chapter highlights paint once reader.js actually loads it.
            if (!view.pdf && AppReader.relocationSeq === 0)
                return
            if (view.pendingStartListening) {
                view.pendingStartListening = false
                Qt.callLater(view.startListening)
            }
            if (AppReader.chapter !== view.decoratedChapter) {
                view.decoratedChapter = AppReader.chapter
                view.decorate()
                if (AppBookSearch.count > 0 || view.foundChapter >= 0)
                    view.markFound(true)
                // Back in the chapter being read aloud: its sentence at once.
                if (AppNarration.active && AppNarration.chapter === AppReader.chapter && AppNarration.sentenceStart >= 0)
                    view.surfaceSpeak(AppNarration.sentenceStart, AppNarration.sentenceEnd, false, AppNarration.chapter)
            }
        }
        function onBookChanged() { view.decoratedChapter = -1 }
        function onListenRequested(chapter, offset) {
            view.leaveVoice()
            AppNarration.start(chapter, offset)
        }
        function onSelected(selection) {
            view.selection = selection && selection.text ? selection : ({})
            if (selection && selection.text)
                view.showTip("select", qsTr("Right-click words for Define, Explain, Translate, or a picture of the moment."))
            if (selection && selection.text) {
                selectionBar.forMark = false
                selectionBar.target = selection
                selectionBar.place(view.mapRect(selection), readingStage)
                selectionBar.visible = true
            } else if (!selectionBar.forMark) {
                selectionBar.visible = false
            }
        }
        function onMarkChosen(id, rect) {
            const mark = AppMarks.mark(id)
            if (!mark.id)
                return
            selectionBar.forMark = true
            selectionBar.target = mark
            selectionBar.place(view.mapRect(rect), readingStage)
            selectionBar.visible = true
        }
    }
    Connections {
        target: AppMarks
        function onChanged() {
            if (selectionBar.visible && selectionBar.forMark) {
                const mark = AppMarks.mark(selectionBar.target.id)
                if (!mark.id || mark.uuid !== selectionBar.target.uuid)
                    selectionBar.visible = false
                else
                    selectionBar.target = mark
            }
            view.decorate()
        }
    }
    function mapRect(rect) {
        const src = view.pdf ? view.pdfSurface : view.web
        if (!src)
            return rect
        const at = src.mapToItem(readingStage, rect.x, rect.y)
        return { x: at.x, y: at.y, width: rect.width, height: rect.height }
    }

    // B: a bookmark on the page in view, or off it again.
    readonly property int pageBookmark: AppMarks.count >= 0 && AppReader.open
        ? AppMarks.bookmarkBetween(AppReader.chapter, AppReader.pageStart, Math.max(AppReader.pageEnd, AppReader.pageStart + 1)) : 0
    function toggleBookmark() {
        if (view.pageBookmark) {
            AppMarks.remove(view.pageBookmark)
            view.showToast(qsTr("Bookmark removed"), qsTr("Undo"), () => AppMarks.undo())
        } else {
            AppMarks.addBookmark(AppReader.chapter, AppReader.pageStart, AppReader.snippet, AppReader.titleOfChapter(AppReader.chapter))
            view.showToast(qsTr("Bookmarked"))
        }
    }

    function showMarks() {
        contents.close()
        appearance.close()
        voicePanel.close()
        companionPanel.close()
        marksPanel.show()
    }
    // The companion, on its own or for words on the page.
    function showCompanion(tab, focusInput) {
        contents.close()
        appearance.close()
        voicePanel.close()
        marksPanel.close()
        companionPanel.show(tab, !!focusInput)
    }
    // Supports both `askCompanion(question)` (from Main.qml / CommandPalette)
    // and `askCompanion(feature, target)` (from SelectionBar / pageMenu).
    function askCompanion(arg1, arg2) {
        if (arg2 !== undefined && arg2 !== null) {
            const feature = arg1
            const target = arg2
            if (!target || !target.text)
                return
            view.lastCompanionTarget = { chapter: target.chapter, start: target.start, end: target.end, text: target.text }
            view.showCompanion("selection")
            if (feature === "define")
                AppCompanion.define(target.text, target.chapter, target.start)
            else if (feature === "explain")
                AppCompanion.explain(target.text, target.chapter, target.end)
            else
                AppCompanion.translate(target.text, target.chapter, target.end)
            return
        }
        view.showCompanion("ask", true)
        const question = String(arg1 || "").trim()
        if (question !== "")
            AppCompanion.ask(question)
    }
    function showVoices(openOffline) {
        contents.close()
        appearance.close()
        marksPanel.close()
        companionPanel.close()
        voicePanel.show(!!openOffline)
    }
    function showChrome() {
        view.chromeShown = true
        chromeTimer.restart()
    }
    function triggerPageTurnSound(direction) {
        if ((direction > 0 && AppReader.atEnd) || (direction < 0 && AppReader.atStart))
            return
        if (activeSettings.pageTurnSound && !AppNarration.playing)
            AppReader.playPageTurn(direction)
    }

    // Typography and theme changes reach the page together, once.
    Timer {
        id: styleTimer
        interval: 50
        onTriggered: if ((view.surfaceReady || view.pdf) && AppReader.open) view.surfaceSetStyle(view.style())
    }
    onLookChanged: styleTimer.restart()
    Connections {
        target: AppTheme
        function onChanged() { styleTimer.restart() }
    }
    Connections {
        target: AppReader
        function onAppearanceChanged() { styleTimer.restart() }
        function onPageTurnRequested(direction) { view.triggerPageTurnSound(direction) }
        function onJumpRecorded(label) {
            view.jumpPillLabel = label
            view.jumpPillVisible = true
            jumpPillTimer.restart()
        }
        function onImageChosen(source, caption) {
            lightbox.openImage(source, caption)
        }
    }
    Connections {
        target: activeSettings
        function onFontChanged() { styleTimer.restart() }
        function onFontScaleChanged() { styleTimer.restart() }
        function onFontWeightChanged() { styleTimer.restart() }
        function onLineHeightChanged() { styleTimer.restart() }
        function onParagraphSpacingChanged() { styleTimer.restart() }
        function onMarginsChanged() { styleTimer.restart() }
        function onJustifyChanged() { styleTimer.restart() }
        function onHyphenateChanged() { styleTimer.restart() }
        function onDropCapChanged() { styleTimer.restart() }
        function onLayoutChanged() { styleTimer.restart() }
        function onAnimateChanged() { styleTimer.restart() }
        function onPublisherChanged() { styleTimer.restart() }
        function onPdfCropChanged() { styleTimer.restart() }
        function onPdfOriginalColorsChanged() { styleTimer.restart() }
        function onPdfFitChanged() { styleTimer.restart() }
    }

    Connections {
        target: AppDownload
        function onBlocksWanted(chapter) { view.surfaceRequestSpeakable(chapter) }
        function onReady() { view.showToast(qsTr("Ready to listen offline")) }
        function onChanged() { if (view.web) view.web.updateLifecycleState() }
    }
    Connections {
        target: AppNarration
        function onBlocksWanted(chapter) { view.surfaceRequestSpeakable(chapter) }
        function onSpeaking(chapter, start, end) {
            // A PDF shows two pages at once and finds its own way to the page.
            if (chapter === AppReader.chapter || view.pdf)
                view.surfaceSpeak(start, end, AppNarration.following, chapter)
            else if (AppNarration.following)
                view.surfaceGoToAndSpeak({ chapter: chapter, offset: start, instant: true, quiet: true, automated: true },
                                         start, end, true)
        }
        function onStateChanged() {
            if (AppNarration.active) {
                view.chromeShown = false
                view.showTip("listen", qsTr(", and . skip a paragraph, < and > change the speed. Hide to the tray from the listening bar to keep listening in the background."))
            }
            if (AppNarration.active !== view.listening) {
                view.listening = AppNarration.active
                styleTimer.restart()
            }
            if (!AppNarration.active)
                view.surfaceHighlight("cb-speaking", [])
            if (view.web)
                view.web.updateLifecycleState()
        }
        function onNeedsKey() {
            view.showToast(qsTr("Listening uses your Gemini key. Add it to start."))
            view.showSettingsRequested("intelligence")
        }
        function onVoiceMissing() {
            // No voice at all yet: offer the one for this book, right here.
            const pack = AppVoicePacks.supported && AppNarration.hasPendingStart && !AppNarration.voice.startsWith("builtin:")
                         ? AppVoicePacks.offer(AppReader.language) : ({})
            if (pack.voice) {
                view.listenOffer.show()
                return
            }
            view.showToast(qsTr("That voice isn't downloaded yet. Choose or download one."))
            view.showVoices()
        }
    }

    // Back from another workspace, monitor sleep, or tray: force Qt Quick and
    // Chromium's Viz compositor to produce and bind a fresh frame, even when
    // Clothbound returns tiled and unfocused. A single coalesced 1 px bottom-margin
    // nudge (inside the solid reading margin) forces visualPropertiesChanged()
    // to allocate a new LocalSurfaceId and backing GPU texture, while reader.js
    // explicitly suppresses relayout during the transient nudge so text lines
    // never reflow or shift.
    property bool surfaceNudge: false

    function clearSurfaceNudge() {
        nudgeRestoreTimer.stop()
        if (view.surfaceNudge) {
            view.surfaceNudge = false
            if (!view.pdf && view.surfaceReady && view.web)
                view.runWebJs("clothbound.endSurfaceNudge && clothbound.endSurfaceNudge()")
        }
    }

    function runSurfacePaint() {
        if (!AppReader.open || !view.hostVisible)
            return
        if (view.pdf) {
            if (view.pdfSurface)
                AppSurfaceWatcher.forceItemUpdate(view.pdfSurface)
            return
        }
        if (!view.surfaceReady || !view.web)
            return
        AppSurfaceWatcher.forceItemUpdate(view.web)
        view.runWebJs("clothbound.refresh && clothbound.refresh()")
    }

    function refreshSoon(reason) {
        if (!AppReader.open || !view.hostVisible)
            return
        if (view.pdf) {
            if (view.pdfSurface)
                AppSurfaceWatcher.forceItemUpdate(view.pdfSurface)
            return
        }
        if (!view.surfaceReady || !view.web)
            return
        AppSurfaceWatcher.forceItemUpdate(view.web)
        if (!view.surfaceNudge && !view.epubLoading && AppSurfaceWatcher.takeSurfaceNudge(reason)) {
            view.runWebJs("clothbound.beginSurfaceNudge && clothbound.beginSurfaceNudge()")
            view.surfaceNudge = true
            nudgeRestoreTimer.restart()
        }
        refreshTimer.restart()
        refreshLater.restart()
    }

    Connections {
        target: AppSurfaceWatcher
        function onRepaintRequested(reason) { view.refreshSoon(reason) }
        function onExposedChanged() {
            if (!AppSurfaceWatcher.exposed) {
                view.clearSurfaceNudge()
                refreshTimer.stop()
                refreshLater.stop()
            }
        }
    }
    Connections {
        target: view.hostWindow
        enabled: view.hostWindow !== null
        function onVisibleChanged() {
            if (!view.hostVisible) {
                view.clearSurfaceNudge()
                AppSurfaceWatcher.resetSurfaceNudgeCooldown()
                refreshTimer.stop()
                refreshLater.stop()
            }
            if (view.web)
                view.web.updateLifecycleState()
        }
    }
    onPdfChanged: if (view.pdf) view.clearSurfaceNudge()
    Timer {
        id: nudgeRestoreTimer
        interval: 32
        onTriggered: {
            view.surfaceNudge = false
            if (!view.pdf && view.surfaceReady && AppReader.open && view.web) {
                view.runWebJs("clothbound.endSurfaceNudge && clothbound.endSurfaceNudge()")
                AppSurfaceWatcher.forceItemUpdate(view.web)
            }
        }
    }
    Timer { id: refreshTimer; interval: 16; onTriggered: view.runSurfacePaint() }
    Timer { id: refreshLater; interval: 320; onTriggered: view.runSurfacePaint() }

    Connections {
        target: AppReader
        function onSurfaceReady() {
            view.surfaceReady = true
            if (AppReader.open && !view.pdf)
                view.openBook()
        }
        function onBookChanged() {
            if (!AppReader.open) {
                view.closeBook()
                return
            }
            if (AppReader.format === "pdf")
                view.showTip("pdf", qsTr("PDF pages follow your reading theme. W fits width, 0 fits page, 1 is actual size, and + / − zoom."))
            else
                view.webNeeded = true
            view.closePanels()
            // J3 first book: reveal the top bar gently alongside the tips bar.
            view.chromeShown = view.onboardingTips.indexOf("keys") < 0
            if (view.chromeShown)
                chromeTimer.restart()
            view.openBook()
        }
        function onTap(zone) {
            if (zone === "turn")
                view.leaveVoice()
            else if (zone === "center")
                view.chromeShown ? (view.chromeShown = false) : view.showChrome()
        }
        function onExternalLink(url) {
            view.pendingExternalUrl = url
        }
        function onKey(key, modifiers) { view.pageKey(key, modifiers) }
    }

    // Keys typed while the page had the focus come back here.
    function pageKey(key, modifiers) {
        const shift = (modifiers & 1) !== 0, ctrl = (modifiers & 2) !== 0, alt = (modifiers & 4) !== 0, meta = (modifiers & 8) !== 0
        if (ctrl && !alt && !meta) {
            if (key === "q" || key === "Q") {
                if (view.hostWindow && typeof view.hostWindow.quitApp === "function")
                    view.hostWindow.quitApp()
                return
            }
            if (key === "w" || key === "W") {
                if (view.hostWindow && typeof view.hostWindow.close === "function")
                    view.hostWindow.close()
                return
            }
        }
        if (view.modalOpen || view.typing)
            return
        const plain = !ctrl && !alt && !meta
        if (alt && !ctrl && !meta) {
            if (key === "ArrowLeft") { view.back(); return }
            if (key === "ArrowRight") { view.forward(); return }
            return
        }
        if (shift && !ctrl && !alt && !meta && AppNarration.active) {
            if (key === "ArrowLeft") { AppNarration.skipSeconds(-15); return }
            if (key === "ArrowRight") { AppNarration.skipSeconds(15); return }
        }
        if (ctrl && !alt && !meta) {
            if (key === "f" || key === "F") searchBar.show()
            else if (key === "+" || key === "=") view.resize(0.05)
            else if (key === "-") view.resize(-0.05)
            else if (key === "0") view.resize(0)
            else if (key === "1" && view.pdf) view.setPdfFit("actual", true)
            else if (key === ",") view.showSettingsRequested("")
            else if ((key === "z" || key === "Z") && shift && AppMarks.canRedo) AppMarks.redo()
            else if ((key === "z" || key === "Z") && !shift && AppMarks.canUndo) {
                const what = AppMarks.undoText
                AppMarks.undo()
                view.showToast(qsTr("Undid: %1").arg(what))
            }
            return
        }
        if (key === "Escape") { view.dismiss(); return }
        if (!plain)
            return
        if (key === "ArrowRight") { AppReader.rtl ? view.prev() : view.next() }
        else if (key === "ArrowLeft") { AppReader.rtl ? view.next() : view.prev() }
        else if (key === "ArrowDown" && view.pdf) view.scrollVertical(1)
        else if (key === "ArrowUp" && view.pdf) view.scrollVertical(-1)
        else if (key === "l") view.next()
        else if (key === "h") view.prev()
        else if (key === "PageDown" || key === "j" || (key === " " && !shift)) view.pageStep(1)
        else if (key === "PageUp" || key === "k" || (key === " " && shift)) view.pageStep(-1)
        else if (key === "]") view.nextChapter()
        else if (key === "[") view.prevChapter()
        else if (key === "t" || key === "T") { contents.open ? contents.close() : view.showContents() }
        else if (key === "a" || key === "A") { appearance.open ? appearance.close() : view.showAppearance() }
        else if (key === "g" || key === "G") goToBox.show()
        else if (key === "b" || key === "B") view.toggleBookmark()
        else if (key === "m" || key === "M") { marksPanel.open ? marksPanel.close() : view.showMarks() }
        else if (key === "c" || key === "C") { companionPanel.open ? companionPanel.close() : view.showCompanion("ask") }
        else if ((key === "x" || key === "X") && view.pdf) view.toggleSnipMode()
        else if (key === "v" || key === "V") { voicePanel.open ? voicePanel.close() : view.showVoices() }
        else if (key === "/") searchBar.show()
        else if (key === "n" && AppBookSearch.count > 0) searchBar.next()
        else if (key === "N" && AppBookSearch.count > 0) searchBar.previous()
        else if (key === "Tab") { if (view.readingViewportFocused) view.chromeShown ? (view.chromeShown = false) : view.showChrome() }
        else if (key === "p" && !shift) AppNarration.active ? AppNarration.toggle() : view.listen()
        else if ((key === "P" || (key === "p" && shift)) && AppNarration.active) AppNarration.stop()
        else if (key === "," && AppNarration.active) AppNarration.previousParagraph()
        else if (key === "." && AppNarration.active) AppNarration.nextParagraph()
        else if (key === "<" && AppNarration.active) AppNarration.rate = AppNarration.rate - 0.1
        else if (key === ">" && AppNarration.active) AppNarration.rate = AppNarration.rate + 0.1
        else if (key === "d" || key === "D") view.cycleTheme()
        else if (key === "+" || key === "=") view.resize(0.05)
        else if (key === "-") view.resize(-0.05)
        else if (key === "0") view.resize(0)
        else if ((key === "w" || key === "W") && view.pdf) view.setPdfFit("width", true)
        else if (key === "1" && view.pdf) view.setPdfFit("actual", true)
        else if (key === "f" || key === "F" || key === "F11") {
            if (view.hostWindow && typeof view.hostWindow.toggleFullScreen === "function")
                view.hostWindow.toggleFullScreen()
        } else if (key === "?") {
            if (view.hostWindow)
                view.hostWindow.helpVisible = !view.hostWindow.helpVisible
        } else if (key === "q" || key === "Q") {
            if (view.hostWindow && typeof view.hostWindow.quitApp === "function")
                view.hostWindow.quitApp()
        }
    }

    Rectangle {
        anchors.fill: parent
        color: view.look.bg
        Behavior on color {
            enabled: !AppTheme.reducedMotion
            ColorAnimation { duration: 200; easing.type: Easing.OutCubic }
        }
    }

    // The reading stage: fills the window normally, and shrinks cleanly by the
    // docked Companion drawer width on wide windows without per-frame resize
    // spam so users can read and select words beside Companion (04_companion).
    Item {
        id: readingStage
        anchors.left: parent.left
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.right: parent.right
        anchors.rightMargin: view.pdf ? Math.round(view.companionLiveDockWidth) : view.companionDockWidth
        Accessible.role: Accessible.Document
        Accessible.name: AppReader.title !== "" ? AppReader.title : qsTr("Reading page")

        Loader {
            id: pdfLoader
            anchors.fill: parent
            active: view.pdf
            visible: view.pdf
            focus: view.pdf
            sourceComponent: PdfSurface {
                id: pdfSurfaceItem
                anchors.fill: parent
                look: view.look
                liveResizing: view.companionSliding || view.companionResizing
                onContextMenuRequested: (x, y) => {
                    const place = pdfSurfaceItem.placeAt(x, y)
                    if (!place)
                        return
                    view.pageMenu.place = place
                    view.pageMenu.popup(pdfSurfaceItem, x, y)
                }
                onSnipActionTriggered: (action, base64Png, pageIndex, prompt) => {
                    view.showCompanion("ask")
                    AppCompanion.askAboutSnipBase64(base64Png, action, prompt || "", pageIndex)
                }
            }
        }

        Loader {
            id: webLoader
            readonly property real epubDockGlide: (!view.pdf && view.companionSliding && !AppTheme.reducedMotion)
                                                  ? (view.companionDocked
                                                     ? Math.round(view.companionTargetWidth * (1 - view.companionPanel.slideProgress) / 2)
                                                     : -Math.round(view.companionTargetWidth * view.companionPanel.slideProgress / 2))
                                                  : 0
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.leftMargin: epubDockGlide
            anchors.rightMargin: -epubDockGlide
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            anchors.bottomMargin: view.surfaceNudge && parent.height > 2 ? 1 : 0
            active: view.webNeeded
            visible: !view.pdf
            opacity: view.pdf ? 0 : 1
            enabled: !view.pdf
            sourceComponent: webComponent
        }

        // Subtle cold-start loading indicator while WebEngine boots and renders
        // the opening EPUB chapter, delayed slightly so warm loads never flicker.
        Item {
            id: epubSpinner
            anchors.centerIn: parent
            width: 40
            height: 40
            property bool shown: false
            visible: opacity > 0.01
            opacity: shown && view.epubLoading ? 0.6 : 0
            Behavior on opacity { NumberAnimation { duration: AppTheme.reducedMotion ? 0 : 180 } }
            Timer {
                interval: 180
                running: view.epubLoading
                onTriggered: epubSpinner.shown = true
            }
            Connections {
                target: view
                function onEpubLoadingChanged() {
                    if (!view.epubLoading)
                        epubSpinner.shown = false
                }
            }
            BusyIndicator {
                anchors.centerIn: parent
                running: epubSpinner.visible
                implicitWidth: 28
                implicitHeight: 28
            }
        }

        // Reveal reading chrome consistently: moving into the top 56 px edge
        // ALWAYS reveals the top bar (including while listening or in zoomed /
        // Fit-to-Width PDFs), while mid-page pointer drift stays quiet during
        // listening or PDF panning so text is never obscured.
        property real lastPointerX: -1
        property real lastPointerY: -1
        HoverHandler {
            id: pointerWatch
            onHoveredChanged: {
                if (!pointerWatch.hovered) {
                    readingStage.lastPointerX = -1
                    readingStage.lastPointerY = -1
                    return
                }
                const py = pointerWatch.point.position.y
                if (py <= 56 && !view.modalPanelOpen && !lightbox.open
                    && !(view.pdf && view.pdfSurface && (view.pdfSurface.snipMode || view.pdfSurface.peekOpen)))
                    view.showChrome()
            }
            onPointChanged: {
                const px = pointerWatch.point.position.x
                const py = pointerWatch.point.position.y
                const canReveal = !view.modalPanelOpen && !lightbox.open
                                  && !(view.pdf && view.pdfSurface && (view.pdfSurface.snipMode || view.pdfSurface.peekOpen))
                if (canReveal) {
                    const nearTopEdge = py <= 56
                    const nearBottomEdge = py >= readingStage.height - 84
                    const zoomedPdf = view.pdf && view.pdfSurface && view.pdfSurface.zoomedIn
                    if (nearTopEdge) {
                        if (readingStage.lastPointerX < 0 || Math.hypot(px - readingStage.lastPointerX, py - readingStage.lastPointerY) >= 2)
                            view.showChrome()
                    } else if (readingStage.lastPointerX >= 0 && !AppNarration.active) {
                        const dist = Math.hypot(px - readingStage.lastPointerX, py - readingStage.lastPointerY)
                        if (zoomedPdf) {
                            if (nearBottomEdge && dist >= 4)
                                view.showChrome()
                        } else if (dist >= 6) {
                            view.showChrome()
                        }
                    }
                }
                readingStage.lastPointerX = px
                readingStage.lastPointerY = py
            }
        }

        Timer {
            id: jumpPillTimer
            interval: 12000
            onTriggered: view.jumpPillVisible = false
        }

        // Top/bottom chrome, running head, folios, first-book tips, jump-back pill,
        // GPU-accelerated bookmark dog-ear, and first-listen offer popover.
        ReaderChrome {
            id: readerChrome
            z: 2
            anchors.fill: parent
            stageItem: readingStage
            look: view.look
            pdf: view.pdf
            chromeShown: view.chromeShown
            modalPanelOpen: view.modalPanelOpen
            scrollLayout: activeSettings.layout === "scroll"
            pdfZoomedIn: !!(view.pdf && view.pdfSurface && view.pdfSurface.zoomedIn)
            contentsOpen: view.contents.open
            contentsWidth: view.contents.width
            contentsResizing: view.contents.resizing
            citeMenuOpened: view.citeMenu.opened
            firstBookTipsActive: view.firstBookTipsActive
            firstBookTipsModel: view.firstBookTipsModel
            jumpPillVisible: view.jumpPillVisible
            jumpPillLabel: view.jumpPillLabel
            pageBookmark: view.pageBookmark
            footerInset: view.footerInset
            listenBarHeight: listenBar.height
            rightToolsWidth: tools.width
            rightToolsMargin: tools.anchors.rightMargin
            listenButtonCenterX: tools.x + listenButton.x + listenButton.width / 2

            onCloseRequested: view.closeRequested()
            onToggleContents: view.contents.open ? view.contents.close() : view.showContents()
            onCiteMenuRequested: (anchor, x, y) => view.citeMenu.popup(anchor, x, y)
            onGoToTarget: (target) => view.goTo(target)
            onShowGoTo: view.goToBox.show()
            onPrevPageRequested: view.prev()
            onNextPageRequested: view.next()
            onJumpBack: view.back()
            onDismissJumpPill: view.jumpPillVisible = false
            onDismissFirstBookTips: {
                if (view.onboardingSettings)
                    view.onboardingSettings.tips = (view.onboardingSettings.tips || []).concat(["keys"])
                chromeTimer.restart()
            }
            onToggleBookmark: view.toggleBookmark()
            onShowVoices: view.showVoices()
            onFocusPageRequested: view.focusPage()

            Row {
                id: tools
                anchors.right: parent.right
                anchors.rightMargin: 52
                anchors.verticalCenter: parent.verticalCenter
                spacing: 4

                IconButton {
                    implicitWidth: 32
                    implicitHeight: 30
                    tabFocusable: view.chromeShown
                    look: view.look
                    glyph: Icons.search
                    active: view.searchBar.open
                    tip: qsTr("Search in book (/)")
                    onClicked: view.searchBar.open ? view.searchBar.close() : view.searchBar.show()
                }
                IconButton {
                    implicitWidth: 32
                    implicitHeight: 30
                    tabFocusable: view.chromeShown
                    look: view.look
                    glyph: Icons.bookmark
                    active: view.marksPanel.open
                    tip: qsTr("Highlights and notes (M)")
                    onClicked: view.marksPanel.open ? view.marksPanel.close() : view.showMarks()
                }
                IconButton {
                    implicitWidth: 32
                    implicitHeight: 30
                    tabFocusable: view.chromeShown
                    look: view.look
                    tip: qsTr("Appearance (A)")
                    active: view.appearance.open
                    contentItem: Label {
                        text: "Aa"
                        font.family: "Literata"
                        font.pixelSize: 15
                        font.weight: Font.Medium
                        color: view.appearance.open ? view.look.link : (view.look.inkSoft || view.look.fg)
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                    onClicked: view.appearance.open ? view.appearance.close() : view.showAppearance()
                }
                Item {
                    id: listenButton
                    width: 32
                    height: 30
                    // Subtle accent halo inviting First Listen while J3 tips are active (12_j3_first_book:468).
                    Rectangle {
                        anchors.fill: parent
                        visible: view.firstBookTipsActive && !AppNarration.active
                        radius: Ui.radius(7, AppTheme.radius)
                        color: Ui.tint(view.look.link, 0.12)
                        border.width: 2
                        border.color: Ui.tint(view.look.link, 0.35)
                    }
                    IconButton {
                        anchors.fill: parent
                        tabFocusable: view.chromeShown
                        look: view.look
                        glyph: Icons.headphones
                        tone: view.firstBookTipsActive ? view.look.link : (view.look.inkSoft || view.look.fg)
                        active: AppNarration.active
                        tip: AppNarration.active ? qsTr("Stop listening (⇧P)") : qsTr("Listen (P)")
                        onClicked: view.listen()
                    }
                }
                IconButton {
                    visible: AppReader.isPdf
                    implicitWidth: 32
                    implicitHeight: 30
                    tabFocusable: view.chromeShown
                    look: view.look
                    glyph: "M4 8.5 V5.5 Q4 4 5.5 4 H8.5 M15.5 4 H18.5 Q20 4 20 5.5 V8.5 M20 15.5 V18.5 Q20 20 18.5 20 H15.5 M8.5 20 H5.5 Q4 20 4 18.5 V15.5 M12 9 V15 M9 12 H15"
                    active: !!view.pdfSurface && view.pdfSurface.snipMode
                    tip: qsTr("Snip region (X)")
                    onClicked: view.toggleSnipMode()
                }
                IconButton {
                    implicitWidth: 32
                    implicitHeight: 30
                    tabFocusable: view.chromeShown
                    look: view.look
                    glyph: Icons.sparkle
                    active: view.companionPanel.open
                    tip: qsTr("Companion (C)")
                    onClicked: view.companionPanel.open ? view.companionPanel.close() : view.showCompanion("ask")
                }
            }
        }

        SelectionBar {
            id: selectionBar
            visible: false
            z: 6
            look: view.look
            onHighlight: (color) => {
                if (selectionBar.forMark) {
                    AppMarks.setColor(selectionBar.target.id, color)
                } else {
                    AppMarks.addHighlight(selectionBar.target.chapter, selectionBar.target.start, selectionBar.target.end,
                                          selectionBar.target.text, color, AppReader.titleOfChapter(selectionBar.target.chapter))
                    view.surfaceClearSelection()
                }
                selectionBar.visible = false
            }
            onAskCompanion: (feature) => {
                view.askCompanion(feature, selectionBar.target)
                selectionBar.visible = false
            }
            onDefineHere: {
                if (!selectionBar.target || !(selectionBar.target.text || selectionBar.target.quote))
                    return
                const text = selectionBar.target.text || selectionBar.target.quote
                view.lastCompanionTarget = { chapter: selectionBar.target.chapter, start: selectionBar.target.start,
                                             end: selectionBar.target.end, text: text }
                AppCompanion.define(text, selectionBar.target.chapter, selectionBar.target.start)
            }
            onMoreInCompanion: {
                view.showCompanion("selection")
                selectionBar.visible = false
            }
            onNote: {
                const id = selectionBar.forMark ? selectionBar.target.id
                    : AppMarks.addHighlight(selectionBar.target.chapter, selectionBar.target.start, selectionBar.target.end,
                                            selectionBar.target.text, "yellow", AppReader.titleOfChapter(selectionBar.target.chapter))
                if (!selectionBar.forMark)
                    view.surfaceClearSelection()
                selectionBar.visible = false
                view.noteEditor.show(id)
            }
            onCopy: {
                AppReader.copyText(selectionBar.target.text)
                if (!selectionBar.forMark)
                    view.surfaceClearSelection()
                selectionBar.visible = false
                view.showToast(qsTr("Copied"))
            }
            onListen: {
                view.surfaceClearSelection()
                selectionBar.visible = false
                AppNarration.start(selectionBar.target.chapter, selectionBar.target.start)
            }
            onRemove: {
                AppMarks.remove(selectionBar.target.id)
                selectionBar.visible = false
                view.showToast(qsTr("Highlight removed"), qsTr("Undo"), () => AppMarks.undo())
            }
        }

        // Inline confirmation bar showing the full external URL before launching.
        Rectangle {
            id: externalLinkBar
            visible: view.pendingExternalUrl !== ""
            z: 12; anchors.horizontalCenter: parent.horizontalCenter; anchors.bottom: parent.bottom
            anchors.bottomMargin: Math.max(24, listenBar.height + 24)
            width: Math.min(parent.width - 32, 620); height: externalLinkCol.implicitHeight + 20
            radius: Ui.radius(12, AppTheme.radius); color: view.look.popover; border.width: 1; border.color: view.look.line
            Accessible.role: Accessible.Dialog; Accessible.name: view.pendingExternalUrl
            Column {
                id: externalLinkCol
                anchors { left: parent.left; right: parent.right; verticalCenter: parent.verticalCenter; margins: 12 }
                spacing: 8
                Label {
                    width: parent.width; text: view.pendingExternalUrl; textFormat: Text.PlainText
                    color: view.look.fg; font.pixelSize: 12; wrapMode: Text.WrapAnywhere; maximumLineCount: 3; elide: Text.ElideMiddle
                }
                Row {
                    anchors.right: parent.right; spacing: 8
                    TextButton {
                        size: "compact"; ghost: true; look: view.look; text: qsTr("Cancel")
                        Accessible.role: Accessible.Button; Accessible.name: qsTr("Cancel opening external link")
                        onClicked: view.cancelExternalLink()
                    }
                    TextButton {
                        size: "compact"; look: view.look; text: qsTr("Copy")
                        Accessible.role: Accessible.Button; Accessible.name: qsTr("Copy link")
                        onClicked: { AppReader.copyText(view.pendingExternalUrl); view.cancelExternalLink(); view.showToast(qsTr("Copied")) }
                    }
                    TextButton {
                        size: "compact"; primary: true; look: view.look; text: qsTr("Open")
                        Accessible.role: Accessible.Button; Accessible.name: qsTr("Open link in browser")
                        onClicked: view.confirmExternalLink()
                    }
                }
            }
        }
    }

    component ReaderWebSurface: WebEngineView {
        id: webItem
        profile: AppWebProfile.ensure()
        visible: view.hostVisible && !view.hostMinimized
        backgroundColor: view.look.bg
        function updateLifecycleState() {
            // Keep WebEngine active whenever an EPUB is open (or draining close()),
            // without waiting for readerReveal > 0.01. QtWebEngine refuses
            // Active -> Frozen while visible in the scene graph (e.g. close fade),
            // so freeze only once hidden and idle.
            const actuallyVisible = webItem.visible && webLoader.visible && view.visible
                                    && (!view.parent || view.parent.visible)
            const wantActive = (AppReader.open && !view.pdf) || view.epubClosing
                               || actuallyVisible || AppNarration.active || AppDownload.active
            const target = wantActive
                ? WebEngineView.LifecycleState.Active : WebEngineView.LifecycleState.Frozen
            if (webItem.lifecycleState !== target)
                webItem.lifecycleState = target
        }
        onVisibleChanged: webItem.updateLifecycleState()
        Component.onCompleted: webItem.updateLifecycleState()
        Connections {
            target: webLoader
            function onVisibleChanged() { webItem.updateLifecycleState() }
        }
        Connections {
            target: view
            function onVisibleChanged() { webItem.updateLifecycleState() }
        }
        Connections {
            target: view.parent
            enabled: view.parent !== null
            function onVisibleChanged() { webItem.updateLifecycleState() }
        }
        Connections {
            target: AppReader
            function onBookChanged() { webItem.updateLifecycleState() }
        }
        // Chromium only takes the mouse (selecting words, a tap on the
        // margin) when it has focus; the window's shortcuts still come first.
        activeFocusOnPress: true
        webChannel: channel
        url: "clothbound://local/app/reader.html"
        settings.javascriptCanOpenWindows: false
        settings.localContentCanAccessRemoteUrls: false
        settings.localContentCanAccessFileUrls: false
        settings.localStorageEnabled: false
        settings.dnsPrefetchEnabled: false
        settings.hyperlinkAuditingEnabled: false
        settings.allowRunningInsecureContent: false
        settings.pluginsEnabled: false
        settings.pdfViewerEnabled: false
        settings.focusOnNavigationEnabled: false
        settings.showScrollBars: false
        settings.errorPageEnabled: false
        settings.spatialNavigationEnabled: false
        settings.linksIncludedInFocusChain: false
        // Clothbound's own menu for the page: listening from the place clicked,
        // and the selection's highlight, note and copy.
        onContextMenuRequested: (request) => {
            request.accepted = true
            if (!AppReader.open || view.pdf || !view.surfaceReady)
                return
            const at = Qt.point(request.position.x, request.position.y)
            view.runWebJs("JSON.stringify(clothbound.placeAt(" + at.x + "," + at.y + "))", function(result) {
                if (!AppReader.open || view.pdf)
                    return
                let place = null
                try { place = JSON.parse(result || "null") } catch (e) { return }
                if (!place)
                    return
                view.pageMenu.place = place
                view.pageMenu.popup(webItem, at.x, at.y)
            })
        }
        onNewWindowRequested: (request) => {}
        onNavigationRequested: (request) => {
            const u = request.url.toString()
            if (request.navigationType === WebEngineNavigationRequest.FormSubmittedNavigation) { request.reject(); return }
            if (request.isMainFrame) {
                if (request.navigationType === WebEngineNavigationRequest.LinkClickedNavigation
                    || u !== "clothbound://local/app/reader.html")
                    request.reject()
                return
            }
            if (!request.isMainFrame && (u === "about:blank" || u === "about:srcdoc"))
                return
            if (u.startsWith("clothbound://local/book/"))
                return
            request.reject()
        }
        onJavaScriptConsoleMessage: (level, message, line, source) => {
            if (level === WebEngineView.ErrorMessageLevel || AppRuntime.debugMode)
                console.warn(source.split("/").pop() + ":" + line + ": " + message)
        }
        onLoadingChanged: (request) => {
            if (AppRuntime.debugMode || request.status === WebEngineView.LoadFailedStatus)
                console.warn("reader surface:", request.status, request.url, request.errorString)
        }
        onRenderProcessTerminated: (status, code) => {
            view.clearSurfaceNudge()
            view.surfaceReady = false
            view.decoratedChapter = -1
            webItem.reload()
        }
    }

    Component {
        id: webComponent
        ReaderWebSurface {}
    }

    WebChannel {
        id: channel
        Component.onCompleted: registerObjects({ bridge: AppReader.surfaceBridge })
    }

    // While a modal panel or dialog is open the page underneath is left alone:
    // the wheel does nothing there, and a click outside closes what's open
    // (a note being written is never thrown away by a stray click; docked
    // Companion leaves the reading stage interactive).
    Item {
        id: scrim
        z: 8
        anchors.fill: parent
        readonly property bool dimmed: view.noteEditor.open || view.goToBox.open
        property real dimOpacity: dimmed ? 1 : 0
        Behavior on dimOpacity {
            NumberAnimation {
                duration: AppTheme.reducedMotion ? 90 : (scrim.dimmed ? 200 : 150)
                easing.type: scrim.dimmed ? Easing.OutCubic : Easing.OutQuad
            }
        }
        visible: view.modalPanelOpen || dimOpacity > 0.01
        Rectangle {
            anchors.fill: parent
            opacity: scrim.dimOpacity
            color: view.look.dark
                 ? Qt.rgba(6 / 255, 6 / 255, 8 / 255, 0.50)
                 : Qt.rgba(24 / 255, 20 / 255, 14 / 255, 0.42)
        }
        MouseArea {
            anchors.fill: parent
            enabled: view.modalPanelOpen
            acceptedButtons: Qt.AllButtons
            hoverEnabled: true
            onPressed: (mouse) => {
                mouse.accepted = true
                if (!view.noteEditor.open)
                    view.closePanels()
            }
            onWheel: (wheel) => { wheel.accepted = true }
        }
    }

    // --- Chrome timer (2000 ms, paused while menus/popovers are open) --------
    Timer {
        id: chromeTimer
        interval: 2000
        onTriggered: {
            if (!readerChrome.chromeHovered && !readerChrome.scrubberHovered && !readerChrome.scrubberDragging
                && !view.chromeFocused && !listenBar.menuOpen && !readerChrome.listenOfferOpen
                && !menus.anyOpened && !selectionBar.visible && !readerChrome.keysStripWanted)
                view.chromeShown = false
        }
    }

    Loader {
        id: listenBar
        active: AppNarration.active && view.enabled
        readonly property ListenBar loaded: item as ListenBar
        readonly property bool menuOpen: loaded ? loaded.menuOpen : false
        // Preserve height on Loader for Main.qml's Toast bottomClearance binding.
        height: loaded ? loaded.height : 0
        sourceComponent: ListenBar {
            parent: view
            z: 9
            hostWindow: view.hostWindow
            toastHost: view.toastHost
            showBookInfo: false
            // Centered in the room the side panels leave (VoicePanel is a centered modal sheet).
            readonly property real leftInset: view.contents.open ? view.contents.width : 0
            readonly property real rightInset: view.marksPanel.open ? view.marksPanel.width
                                             : view.companionPanel.open ? view.companionPanel.width
                                             : view.appearance.open ? view.appearance.width : 0
            availableWidth: Math.max(320, view.width - leftInset - rightInset)
            animateSize: !view.panelResizing

            // Animate horizontal center for panel open/close (paused during live
            // side-panel resize) and slide progress for narration start/stop, so
            // the pill's own width/height morph expands symmetrically upward with
            // its bottom edge locked 14 px above the viewport floor.
            property real centerX: leftInset + (view.width - leftInset - rightInset) / 2
            Behavior on centerX {
                enabled: !AppTheme.reducedMotion && !view.panelResizing
                NumberAnimation { duration: 220; easing.type: Easing.OutCubic }
            }
            property real showProgress: AppNarration.active ? 1 : 0
            Behavior on showProgress {
                enabled: !AppTheme.reducedMotion
                NumberAnimation { duration: 240; easing.type: Easing.OutQuart }
            }
            x: Math.round(centerX - width / 2)
            y: Math.round((view.height - height - 14) + (1 - showProgress) * (height + 30))
            visible: showProgress > 0.005
            look: view.look
            onFollowRequested: AppNarration.following = true
            onVoiceRequested: view.voicePanel.open ? view.voicePanel.close() : view.showVoices()
            onListenInBackgroundRequested: view.listenInBackgroundRequested()
        }
    }

    ReaderMenus {
        id: menus
        look: view.look
        pdf: view.pdf
        selection: view.selection
        pageBookmark: view.pageBookmark
        onListenFromPlace: (chapter, offset) => {
            view.leaveVoice()
            AppNarration.start(chapter, offset)
        }
        onHighlightSelection: {
            AppMarks.addHighlight(view.selection.chapter, view.selection.start, view.selection.end,
                                  view.selection.text, "yellow", AppReader.titleOfChapter(view.selection.chapter))
            view.surfaceClearSelection()
            selectionBar.visible = false
        }
        onNoteSelection: {
            const id = AppMarks.addHighlight(view.selection.chapter, view.selection.start, view.selection.end,
                                             view.selection.text, "yellow", AppReader.titleOfChapter(view.selection.chapter))
            view.surfaceClearSelection()
            selectionBar.visible = false
            view.noteEditor.show(id)
        }
        onCopySelection: {
            AppReader.copyText(view.selection.text)
            view.surfaceClearSelection()
            selectionBar.visible = false
            view.showToast(qsTr("Copied"))
        }
        onAskCompanion: (feature, target) => view.askCompanion(feature, target)
        onIllustrateRequested: (fromSelection, place) => {
            view.showCompanion("pictures")
            if (fromSelection)
                AppIllustrator.illustrate(view.selection.text, view.selection.chapter, view.selection.end)
            else
                AppIllustrator.illustrate("", place.chapter, place.offset + 600)
        }
        onToggleSnip: view.toggleSnipMode()
        onCopyCitation: (style) => view.copyCitation(style)
        onToggleBookmark: view.toggleBookmark()
        onShowContents: view.showContents()
        onShowMarks: view.showMarks()
        onShowSearch: view.searchBar.show()
        onShowGoTo: view.goToBox.show()
        onToggleFullScreen: {
            if (view.hostWindow && typeof view.hostWindow.toggleFullScreen === "function")
                view.hostWindow.toggleFullScreen()
        }
        onToastMessage: (msg) => view.showToast(msg)
    }

    ReaderPanels {
        id: panels
        z: 10
        anchors.fill: parent
        look: view.look
        activeSettings: activeSettings
        pdf: view.pdf
        pdfSurface: view.pdfSurface
        readingStage: readingStage
        toastHost: view.toastHost
        debugModeEnabled: AppRuntime.debugMode
        onFocusPageRequested: view.focusPage()
        onGoToRequested: (target) => view.goTo(target)
        onSampleTextRequested: (callback) => view.surfaceSampleText(callback)
        onStartListeningRequested: view.startListening()
        onAppearanceSettingChanged: (key, value) => view.setAppearance(key, value)
        onPdfFitChosen: (mode) => view.setPdfFit(mode, false)
        onBookOverrideToggled: (enabled) => view.setBookOverride(enabled)
        onSearchHitJumped: (hit) => view.showFound(hit)
        onShowSettingsRequested: (section) => view.showSettingsRequested(section)
        onToastMessage: (msg, actionText, actionCb) => view.showToast(msg, actionText, actionCb)
        onSaveAsNoteRequested: (quote, note) => {
            if (!AppReader.open)
                return
            const trimmedQuote = (quote || "").trim()
            const trimmedNote = (note || "").trim()
            if (trimmedQuote === "" && trimmedNote === "")
                return
            const matchTarget = view.selection && view.selection.text && view.selection.text.trim() === trimmedQuote
                ? view.selection
                : (view.lastCompanionTarget && view.lastCompanionTarget.text && view.lastCompanionTarget.text.trim() === trimmedQuote
                   ? view.lastCompanionTarget : null)
            let id = 0
            if (matchTarget && matchTarget.end > matchTarget.start) {
                id = AppMarks.addHighlight(matchTarget.chapter, matchTarget.start, matchTarget.end,
                                           trimmedQuote, "blue", AppReader.titleOfChapter(matchTarget.chapter))
            } else {
                const label = AppReader.titleOfChapter(AppReader.chapter)
                const excerpt = trimmedQuote !== "" ? trimmedQuote : (AppReader.snippet !== "" ? AppReader.snippet : label)
                id = AppMarks.addBookmark(AppReader.chapter, AppReader.pageStart, excerpt, label)
            }
            if (id > 0) {
                if (trimmedNote !== "")
                    AppMarks.setNote(id, trimmedNote)
                view.showToast(qsTr("Saved as note"))
            }
        }
    }

    // Inline EPUB image/SVG lightbox with async image loading, zoom, pan, and caption.
    Loader {
        id: lightbox
        anchors.fill: parent
        z: 50
        property bool wantOpen: false
        property bool animatingOut: false
        active: wantOpen || animatingOut
        readonly property ReaderLightbox loaded: item as ReaderLightbox
        readonly property bool open: loaded ? loaded.open : false
        readonly property real zoom: loaded ? loaded.zoom : 1.0
        Timer {
            id: lightboxUnload
            interval: 0
            repeat: false
            onTriggered: {
                if (!lightbox.loaded || !lightbox.loaded.open) {
                    lightbox.animatingOut = lightbox.loaded !== null && lightbox.loaded.visible
                    lightbox.wantOpen = false
                }
            }
        }
        Connections {
            target: lightbox.loaded
            enabled: lightbox.loaded !== null
            function onVisibleChanged() {
                if (!lightbox.wantOpen && lightbox.animatingOut && lightbox.loaded && !lightbox.loaded.visible)
                    lightboxUnload.restart()
            }
        }
        function openImage(src, cap) {
            if (!src || src === "")
                return
            lightboxUnload.stop()
            lightbox.wantOpen = true
            lightbox.animatingOut = false
            if (lightbox.loaded)
                lightbox.loaded.openImage(src, cap)
        }
        function close() {
            if (lightbox.loaded)
                lightbox.loaded.close()
            if (lightbox.wantOpen || lightbox.animatingOut)
                lightboxUnload.restart()
        }
        function setZoom(next) {
            if (lightbox.loaded)
                lightbox.loaded.setZoom(next)
        }
        sourceComponent: ReaderLightbox {
            anchors.fill: parent
            onClosed: {
                lightboxUnload.restart()
                view.focusPage()
            }
        }
    }

    // --- Keys ----------------------------------------------------------------
    readonly property bool keys: AppReader.open && enabled && visible && !modalPanelOpen && !modalOpen && !typing && !lightbox.open && !(pdf && pdfSurface && pdfSurface.snipMode)
    // Listening keys work with a panel open too, unless a field is taking typing.
    readonly property bool listenKeys: AppReader.open && enabled && visible && !modalOpen && !typing && !lightbox.open
    Shortcut {
        sequence: "C"
        context: Qt.ApplicationShortcut
        enabled: view.keys || (AppReader.open && view.enabled && view.visible && view.companionPanel.open && !view.modalOpen && !view.typing && !lightbox.open)
        onActivated: view.companionPanel.open ? view.companionPanel.close() : view.showCompanion("ask")
    }
    Shortcut { sequence: "X"; context: Qt.ApplicationShortcut; enabled: AppReader.open && view.enabled && view.visible && view.pdf && !view.modalPanelOpen && !view.modalOpen && !view.typing && !lightbox.open; onActivated: view.toggleSnipMode() }
    Shortcut { sequence: "Right"; context: Qt.ApplicationShortcut; enabled: view.keys; onActivated: AppReader.rtl ? view.prev() : view.next() }
    Shortcut { sequence: "Left"; context: Qt.ApplicationShortcut; enabled: view.keys; onActivated: AppReader.rtl ? view.next() : view.prev() }
    Shortcut { sequence: "Down"; context: Qt.ApplicationShortcut; enabled: view.keys && view.pdf; onActivated: view.scrollVertical(1) }
    Shortcut { sequence: "Up"; context: Qt.ApplicationShortcut; enabled: view.keys && view.pdf; onActivated: view.scrollVertical(-1) }
    Shortcut { sequence: "L"; context: Qt.ApplicationShortcut; enabled: view.keys; onActivated: view.next() }
    Shortcut { sequence: "H"; context: Qt.ApplicationShortcut; enabled: view.keys; onActivated: view.prev() }
    Shortcut { sequences: ["PgDown", "J", "Space"]; context: Qt.ApplicationShortcut; enabled: view.keys; onActivated: view.pageStep(1) }
    Shortcut { sequences: ["PgUp", "K", "Shift+Space"]; context: Qt.ApplicationShortcut; enabled: view.keys; onActivated: view.pageStep(-1) }
    Shortcut { sequence: "]"; context: Qt.ApplicationShortcut; enabled: view.keys; onActivated: view.nextChapter() }
    Shortcut { sequence: "["; context: Qt.ApplicationShortcut; enabled: view.keys; onActivated: view.prevChapter() }
    Shortcut { sequence: "Alt+Left"; context: Qt.ApplicationShortcut; enabled: view.keys; onActivated: view.back() }
    Shortcut { sequence: "Alt+Right"; context: Qt.ApplicationShortcut; enabled: view.keys && AppReader.canGoForward; onActivated: view.forward() }
    Shortcut { sequence: "Shift+Left"; context: Qt.ApplicationShortcut; enabled: view.listenKeys && AppNarration.active; onActivated: AppNarration.skipSeconds(-15) }
    Shortcut { sequence: "Shift+Right"; context: Qt.ApplicationShortcut; enabled: view.listenKeys && AppNarration.active; onActivated: AppNarration.skipSeconds(15) }
    Shortcut {
        sequence: "T"
        context: Qt.ApplicationShortcut
        enabled: view.keys || (AppReader.open && view.enabled && view.visible && view.contents.open && !view.modalOpen && !view.typing && !lightbox.open)
        onActivated: view.contents.open ? view.contents.close() : view.showContents()
    }
    Shortcut {
        sequence: "A"
        context: Qt.ApplicationShortcut
        enabled: view.keys || (AppReader.open && view.enabled && view.visible && view.appearance.open && !view.modalOpen && !view.typing && !lightbox.open)
        onActivated: view.appearance.open ? view.appearance.close() : view.showAppearance()
    }
    Shortcut { sequence: "G"; context: Qt.ApplicationShortcut; enabled: view.keys; onActivated: view.goToBox.show() }
    Shortcut { sequence: "B"; context: Qt.ApplicationShortcut; enabled: view.keys; onActivated: view.toggleBookmark() }
    Shortcut {
        sequence: "M"
        context: Qt.ApplicationShortcut
        enabled: view.keys || (AppReader.open && view.enabled && view.visible && view.marksPanel.open && !view.modalOpen && !view.typing && !lightbox.open)
        onActivated: view.marksPanel.open ? view.marksPanel.close() : view.showMarks()
    }
    Shortcut { sequences: [StandardKey.Redo]; context: Qt.ApplicationShortcut; enabled: view.keys && AppMarks.canRedo; onActivated: AppMarks.redo() }
    Shortcut { sequences: [StandardKey.Copy]; context: Qt.ApplicationShortcut; enabled: AppReader.open && view.enabled && view.visible && view.pdf && !!view.pdfSurface && !!view.pdfSurface.selection && !view.modalOpen && !view.typing; onActivated: { AppReader.copyText(view.pdfSurface.selection.text); view.showToast(qsTr("Copied")) } }
    Shortcut { sequences: ["/", StandardKey.Find]; context: Qt.ApplicationShortcut; enabled: view.keys; onActivated: view.searchBar.show() }
    Shortcut { sequence: "N"; context: Qt.ApplicationShortcut; enabled: view.keys && AppBookSearch.count > 0; onActivated: view.searchBar.next() }
    Shortcut { sequence: "Shift+N"; context: Qt.ApplicationShortcut; enabled: view.keys && AppBookSearch.count > 0; onActivated: view.searchBar.previous() }
    Shortcut { sequence: "D"; context: Qt.ApplicationShortcut; enabled: view.keys; onActivated: view.cycleTheme() }
    Shortcut { sequences: ["+", "=", "Ctrl++", "Ctrl+="]; context: Qt.ApplicationShortcut; enabled: AppReader.open && view.enabled && view.visible && !view.modalOpen && !view.typing; onActivated: view.resize(0.05) }
    Shortcut { sequences: ["-", "Ctrl+-"]; context: Qt.ApplicationShortcut; enabled: AppReader.open && view.enabled && view.visible && !view.modalOpen && !view.typing; onActivated: view.resize(-0.05) }
    Shortcut { sequences: ["0", "Ctrl+0"]; context: Qt.ApplicationShortcut; enabled: AppReader.open && view.enabled && view.visible && !view.modalOpen && !view.typing; onActivated: view.resize(0) }
    Shortcut { sequence: "W"; context: Qt.ApplicationShortcut; enabled: view.keys && view.pdf; onActivated: view.setPdfFit("width", true) }
    Shortcut { sequences: ["1", "Ctrl+1"]; context: Qt.ApplicationShortcut; enabled: view.keys && view.pdf; onActivated: view.setPdfFit("actual", true) }
    Shortcut { sequence: "Tab"; context: Qt.ApplicationShortcut; enabled: view.keys && view.readingViewportFocused; onActivated: view.chromeShown ? (view.chromeShown = false) : view.showChrome() }
    Shortcut { sequence: "Esc"; context: Qt.ApplicationShortcut; enabled: AppReader.open && view.enabled && view.visible && !view.modalOpen; onActivated: view.dismiss() }
    // Listening.
    // P listens from the page in view, then pauses and goes on; ⇧P stops.
    Shortcut { sequence: "P"; context: Qt.ApplicationShortcut; enabled: view.listenKeys; onActivated: AppNarration.active ? AppNarration.toggle() : view.listen() }
    Shortcut { sequence: "Shift+P"; context: Qt.ApplicationShortcut; enabled: view.listenKeys && AppNarration.active; onActivated: AppNarration.stop() }
    Shortcut {
        sequence: "V"
        context: Qt.ApplicationShortcut
        enabled: view.keys || (AppReader.open && view.enabled && view.visible && view.voicePanel.open && !view.modalOpen && !view.typing && !lightbox.open)
        onActivated: view.voicePanel.open ? view.voicePanel.close() : view.showVoices()
    }
    Shortcut { sequence: ","; context: Qt.ApplicationShortcut; enabled: view.listenKeys && AppNarration.active; onActivated: AppNarration.previousParagraph() }
    Shortcut { sequence: "."; context: Qt.ApplicationShortcut; enabled: view.listenKeys && AppNarration.active; onActivated: AppNarration.nextParagraph() }
    Shortcut { sequences: ["<", "Shift+,"]; context: Qt.ApplicationShortcut; enabled: view.listenKeys && AppNarration.active; onActivated: AppNarration.rate = AppNarration.rate - 0.1 }
    Shortcut { sequences: [">", "Shift+."]; context: Qt.ApplicationShortcut; enabled: view.listenKeys && AppNarration.active; onActivated: AppNarration.rate = AppNarration.rate + 0.1 }
    Shortcut { sequence: "Media Play"; context: Qt.ApplicationShortcut; enabled: view.listenKeys && AppNarration.active; onActivated: AppNarration.resume() }
    Shortcut { sequence: "Media Pause"; context: Qt.ApplicationShortcut; enabled: view.listenKeys && AppNarration.active; onActivated: AppNarration.pause() }
    Shortcut { sequence: "Toggle Media Play/Pause"; context: Qt.ApplicationShortcut; enabled: view.listenKeys && AppNarration.active; onActivated: AppNarration.toggle() }
}
