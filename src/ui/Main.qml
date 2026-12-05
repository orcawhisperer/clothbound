pragma ComponentBehavior: Bound

import QtCore
import QtQuick
import QtQuick.Controls
import ClothboundCore
import "audio"
import "components"
import "library"
import "reader"
import "settings"

import "components/Icons.js" as Icons
import "components/Themes.js" as Themes
import "components/Ui.js" as Ui

ApplicationWindow {
    id: win
    width: Math.max(minimumWidth, windowSettings.width)
    height: Math.max(minimumHeight, windowSettings.height)
    minimumWidth: 720
    minimumHeight: 480
    visible: true
    title: readerOpen ? AppReader.title + " — Clothbound" : "Clothbound"
    color: AppTheme.ground

    // The Clothbound style reads these roles (see src/ui/style/Clothbound/README.md);
    // every control and popup in the window inherits them.
    palette.window: AppTheme.ground
    palette.windowText: AppTheme.ink1
    palette.base: AppTheme.fill
    palette.alternateBase: AppTheme.fillHover
    palette.text: AppTheme.ink1
    palette.placeholderText: AppTheme.ink4
    palette.button: AppTheme.fill
    palette.buttonText: AppTheme.ink1
    palette.mid: AppTheme.ink3
    palette.midlight: AppTheme.hairline
    palette.dark: AppTheme.separator
    palette.light: AppTheme.overlay
    palette.shadow: AppTheme.shadow
    palette.highlight: AppTheme.accent
    palette.highlightedText: AppTheme.accentForeground
    palette.link: AppTheme.accentInk
    palette.linkVisited: AppTheme.accentSoft
    palette.toolTipBase: AppTheme.overlay
    palette.toolTipText: AppTheme.ink1

    property bool geometryReady: false
    property var pendingJump: null
    property bool pendingListen: false
    property bool pendingVoicesOffline: false
    property string pendingCompanionQuestion: ""

    function focusItemIsEditable(item) {
        if (!item)
            return false
        const ti = item as TextInput
        if (ti)
            return !ti.readOnly
        const te = item as TextEdit
        if (te)
            return !te.readOnly
        return false
    }

    function saveWindowGeometry() {
        if (!geometryReady)
            return
        if (visibility === Window.Maximized) {
            windowSettings.maximized = true
        } else if (visibility === Window.Windowed) {
            windowSettings.maximized = false
            if (width >= minimumWidth)
                windowSettings.width = width
            if (height >= minimumHeight)
                windowSettings.height = height
        }
    }
    onWidthChanged: if (win.geometryReady && win.visibility === Window.Windowed) geometryTimer.restart()
    onHeightChanged: if (win.geometryReady && win.visibility === Window.Windowed) geometryTimer.restart()
    onVisibilityChanged: if (win.geometryReady) win.saveWindowGeometry()
    Timer {
        id: geometryTimer
        interval: 250
        onTriggered: win.saveWindowGeometry()
    }
    Timer {
        id: pendingActionsTimer
        interval: 0
        repeat: false
        onTriggered: win.flushPendingReaderActions()
    }
    Timer {
        id: pendingJumpTimer
        interval: 0
        repeat: false
        onTriggered: win.flushPendingJump()
    }
    Timer {
        id: goToTimer
        interval: 0
        repeat: false
        onTriggered: {
            if (readerLoader.loadedReader)
                readerLoader.loadedReader.pageKey("g", 0)
        }
    }

    Component.onCompleted: {
        // Restore persisted library preferences.
        const validSorts = ["recent", "title", "author", "series", "added", "progress"]
        if (validSorts.indexOf(librarySettings.sortOrder) >= 0)
            AppLibrary.works.sortOrder = librarySettings.sortOrder
        AppLibrary.works.grouped = librarySettings.grouped
        if (librarySettings.viewMode === "list" || librarySettings.viewMode === "grid")
            libraryView.viewMode = librarySettings.viewMode
        libraryView.sidebarCollapsed = librarySettings.sidebarCollapsed
        if (windowSettings.maximized)
            win.visibility = Window.Maximized
        win.geometryReady = true
    }

    function quitApp() {
        win.saveWindowGeometry()
        if (AppNarration.active)
            AppNarration.stop()
        Qt.quit()
    }

    // Closing the window always stops audio and quits Clothbound cleanly.
    // To keep listening in the background intentionally, use the tray button
    // in the listening bar.
    onClosing: (close) => {
        close.accepted = true
        win.quitApp()
    }
    property bool backgroundTold: false
    function listenInBackground() {
        win.hide()
        if (!backgroundTold) {
            backgroundTold = true
            AppDesktop.notify(qsTr("Clothbound keeps reading"),
                              qsTr("Click here, the tray icon, or open Clothbound again to bring the book back. Media keys still control the voice."),
                              true)
        }
    }
    function showAgain() {
        AppInstance.bringBack()
    }
    Connections {
        target: AppDesktop
        function onClicked(token) { AppInstance.bringBack(token) }
    }
    property bool wasNarrationActive: false
    function applyDefaultSleep() {
        const pref = listenSettings.defaultSleep
        if (pref === "chapter")
            AppNarration.sleepAtEndOfChapter()
        else if (pref === "15" || pref === "30" || pref === "60")
            AppNarration.sleepIn(parseInt(pref, 10))
    }
    Connections {
        target: AppNarration
        function onStateChanged() {
            const active = AppNarration.active
            if (active && !win.wasNarrationActive && listenSettings.defaultSleep !== "off"
                && AppNarration.sleepSecondsLeft <= 0 && !AppNarration.sleepAtChapterEnd) {
                win.applyDefaultSleep()
            }
            win.wasNarrationActive = active
            if (!active && win.browsingLibrary)
                win.closeBook()
            if (!active && !win.visible)
                Qt.quit()
        }
    }
    Binding {
        target: AppTrayIcon
        property: "visible"
        value: !win.visible && AppNarration.active
    }
    Binding {
        target: AppTrayIcon
        property: "playing"
        value: AppNarration.playing
    }
    Binding {
        target: AppTrayIcon
        property: "tooltip"
        value: AppNarration.active ? qsTr("Clothbound is reading %1").arg(AppReader.title) : "Clothbound"
    }
    Connections {
        target: AppTrayIcon
        function onActivated() { win.showAgain() }
        function onTogglePlayRequested() { AppNarration.toggle() }
        function onNextRequested() { AppNarration.nextParagraph() }
        function onPreviousRequested() { AppNarration.previousParagraph() }
        function onQuitRequested() { win.quitApp() }
    }

    property bool helpVisible: false
    // True when the user stepped back to the Library while narration stays
    // playing in the background (mini-player style): reader remains live underneath.
    property bool browsingLibrary: false
    readonly property bool readerOpen: AppReader.open && !browsingLibrary
    // Letters are text while any editable field or command palette has focus, not global shortcuts.
    readonly property bool typing: libraryView.typing || commandPalette.open || win.focusItemIsEditable(win.activeFocusItem)
    readonly property bool overlayOpen: helpVisible || libraryView.menuOpen || settingsView.open || welcome.open
                                        || commandPalette.open || libraryView.foldersOpen || libraryView.statsOpen
                                        || libraryView.collectionDialogOpen || libraryView.addUrlOpen
                                        || libraryView.catalogsOpen
    readonly property bool libraryKeys: !readerOpen && !typing && !overlayOpen && !libraryView.detailsOpen

    function confirmDeepLinkAdd(url) {
        const target = String(url || "").trim()
        if (target === "")
            return
        if (win.readerOpen)
            win.closeBook()
        if (settingsView.open)
            settingsView.close()
        if (welcome.open)
            welcome.close()
        if (commandPalette.open)
            commandPalette.close()
        win.helpVisible = false
        libraryView.openAddUrl(target, true)
    }

    function returnToPlayingBook() {
        if (!AppReader.open)
            return
        browsingLibrary = false
        readerLoader.active = true
        if (readerLoader.loadedReader)
            readerLoader.loadedReader.focusPage()
    }
    function openBook(bookId) {
        if (browsingLibrary && AppReader.open && AppReader.bookId === bookId) {
            returnToPlayingBook()
            return
        }
        const book = AppLibrary.book(bookId)
        if (!book.id)
            return
        if (book.problem !== "") {
            toast.show(qsTr("“%1” can't be opened: %2").arg(book.title).arg(book.problem))
            return
        }
        browsingLibrary = false
        if (pendingJump && pendingJump.bookId !== bookId)
            pendingJump = null
        if (!AppReader.openBook(bookId)) {
            toast.show(AppReader.errorString())
            return
        }
        // The reading surface starts loading with the first book and then
        // stays, so later books open at once.
        readerLoader.active = true
    }
    function closeBook() {
        pendingJump = null
        pendingListen = false
        pendingVoicesOffline = false
        pendingCompanionQuestion = ""
        const id = AppReader.bookId
        if (AppNarration.active && !browsingLibrary && AppReader.open) {
            if (readerLoader.loadedReader && typeof readerLoader.loadedReader.leaveForLibrary === "function")
                readerLoader.loadedReader.leaveForLibrary()
            browsingLibrary = true
            libraryView.select(id)
            libraryView.focusGrid()
            return
        }
        browsingLibrary = false
        if (readerLoader.loadedReader)
            readerLoader.loadedReader.closeBook()
        AppReader.close()
        libraryView.select(id)
    }
    function startReaderListening() {
        const rdr = readerLoader.loadedReader
        if (!rdr)
            return
        if (typeof rdr.startListening === "function")
            rdr.startListening()
        else if (typeof rdr.listen === "function")
            rdr.listen()
    }
    function openBookAndListen(bookId) {
        if (AppReader.open && AppReader.bookId === bookId && readerLoader.loadedReader) {
            browsingLibrary = false
            startReaderListening()
            return
        }
        pendingListen = true
        openBook(bookId)
        if (!AppReader.open || AppReader.bookId !== bookId) {
            pendingListen = false
            return
        }
        if (AppReader.format === "pdf")
            pendingActionsTimer.restart()
    }
    function openBookVoicesOffline(bookId) {
        const targetId = bookId > 0 ? bookId : (AppReader.open ? AppReader.bookId : AppLibrary.lastOpenedBook())
        if (targetId <= 0)
            return
        if (AppReader.open && AppReader.bookId === targetId && readerLoader.loadedReader) {
            browsingLibrary = false
            readerLoader.loadedReader.showVoices(true)
            return
        }
        pendingVoicesOffline = true
        openBook(targetId)
        if (!AppReader.open || AppReader.bookId !== targetId) {
            pendingVoicesOffline = false
            return
        }
        if (AppReader.format === "pdf")
            pendingActionsTimer.restart()
    }
    function askCompanion(question) {
        const q = (question || "").trim()
        if (q === "")
            return
        const targetId = AppReader.open ? AppReader.bookId : AppLibrary.lastOpenedBook()
        if (targetId <= 0)
            return
        if (AppReader.open && AppReader.bookId === targetId && readerLoader.loadedReader) {
            browsingLibrary = false
            if (typeof readerLoader.loadedReader.askCompanion === "function") {
                readerLoader.loadedReader.askCompanion(q)
            } else {
                readerLoader.loadedReader.showCompanion("ask", false)
                AppCompanion.ask(q)
            }
            return
        }
        pendingCompanionQuestion = q
        openBook(targetId)
        if (!AppReader.open || AppReader.bookId !== targetId) {
            pendingCompanionQuestion = ""
            return
        }
        if (AppReader.format === "pdf")
            pendingActionsTimer.restart()
    }
    function flushPendingReaderActions() {
        if (!readerLoader)
            return
        const rdr = readerLoader.loadedReader
        if (!AppReader.open || !rdr)
            return
        if (pendingListen) {
            pendingListen = false
            startReaderListening()
        }
        if (pendingVoicesOffline) {
            pendingVoicesOffline = false
            rdr.showVoices(true)
        }
        if (pendingCompanionQuestion !== "") {
            const q = pendingCompanionQuestion
            pendingCompanionQuestion = ""
            if (typeof rdr.askCompanion === "function") {
                rdr.askCompanion(q)
            } else {
                rdr.showCompanion("ask", false)
                AppCompanion.ask(q)
            }
        }
    }
    function toggleFullScreen() {
        visibility = visibility === Window.FullScreen ? Window.Windowed : Window.FullScreen
    }
    function jumpToMark(bookId, chapter, offset) {
        if (AppReader.open && AppReader.bookId === bookId && readerLoader.loadedReader) {
            browsingLibrary = false
            readerLoader.loadedReader.goTo({ chapter: chapter, offset: offset, instant: true })
            return
        }
        pendingJump = { bookId: bookId, chapter: chapter, offset: offset }
        openBook(bookId)
        if (!AppReader.open || AppReader.bookId !== bookId) {
            pendingJump = null
            return
        }
        if (AppReader.format === "pdf") {
            pendingJumpTimer.restart()
        }
    }
    function openBookPassage(bookId, chapter, quote) {
        if (!bookId || bookId <= 0)
            return
        const targetChapter = Math.max(0, chapter || 0)
        const cleanQuote = (quote || "").replace(/\u2026+$/, "").replace(/\s+/g, " ").trim()
        if (AppReader.open && AppReader.bookId === bookId && readerLoader.loadedReader) {
            browsingLibrary = false
            applyJump({ bookId: bookId, chapter: targetChapter, offset: 0, quote: cleanQuote })
            return
        }
        pendingJump = { bookId: bookId, chapter: targetChapter, offset: 0, quote: cleanQuote }
        openBook(bookId)
        if (!AppReader.open || AppReader.bookId !== bookId) {
            pendingJump = null
            return
        }
        if (AppReader.format === "pdf") {
            pendingJumpTimer.restart()
        }
    }
    function applyJump(target) {
        const rdr = readerLoader.loadedReader
        if (!target || !AppReader.open || !rdr)
            return
        const chapter = Math.max(0, target.chapter || 0)
        const offset = Math.max(0, target.offset || 0)
        const quote = (target.quote || "").trim()
        const place = { chapter: chapter, offset: offset, instant: true }
        if (quote !== "") {
            place.snippet = quote.slice(0, 64)
            if (AppReader.format === "pdf") {
                const pageText = AppReader.pdfPageText(chapter)
                const findQuoteSpan = (needle) => {
                    if (!needle || needle.length < 4 || !pageText)
                        return null
                    const escaped = needle.replace(/[.*+?^${}()|[\]\\]/g, "\\$&").replace(/\s+/g, "\\s+")
                    const match = new RegExp(escaped, "i").exec(pageText)
                    return match ? { chapter: chapter, start: match.index, end: match.index + match[0].length } : null
                }
                const hit = findQuoteSpan(quote.slice(0, 64)) || findQuoteSpan(quote.slice(0, 28))
                rdr.goTo(place)
                if (hit) {
                    rdr.js("clothbound.found(" + JSON.stringify([hit]) + "," + JSON.stringify(hit) + ")")
                    rdr.foundChapter = chapter
                }
                return
            }
        }
        rdr.goTo(place)
    }
    function flushPendingJump() {
        if (!readerLoader || !pendingJump || !AppReader.open || AppReader.bookId !== pendingJump.bookId || !readerLoader.loadedReader)
            return
        const target = pendingJump
        pendingJump = null
        applyJump(target)
    }
    function runPaletteAction(actionId) {
        if (actionId === "add-folder") {
            AppPicker.chooseFolders()
        } else if (actionId === "add-books") {
            AppPicker.chooseBooks()
        } else if (actionId === "add-url") {
            if (readerOpen)
                closeBook()
            libraryView.openAddUrl("", false)
        } else if (actionId === "browse-catalogs") {
            if (readerOpen)
                closeBook()
            libraryView.openCatalogs()
        } else if (actionId === "manage-folders") {
            if (readerOpen)
                closeBook()
            libraryView.openFolders()
        } else if (actionId === "rescan") {
            AppLibrary.rescan()
            toast.show(qsTr("Scanning library…"))
        } else if (actionId === "stats") {
            if (readerOpen)
                closeBook()
            libraryView.openStats()
        } else if (actionId === "toggle-view") {
            if (!readerOpen)
                libraryView.toggleViewMode()
        } else if (actionId === "cycle-sort") {
            if (!readerOpen)
                libraryView.cycleSort()
        } else if (actionId === "toggle-grouping") {
            if (!readerOpen)
                libraryView.toggleGrouping()
        } else if (actionId === "continue-reading") {
            const last = AppLibrary.lastOpenedBook()
            if (last > 0)
                openBook(last)
        } else if (actionId === "listen") {
            if (readerOpen && readerLoader.loadedReader) {
                readerLoader.loadedReader.listen()
            } else {
                const last = AppLibrary.lastOpenedBook()
                if (last > 0)
                    openBookAndListen(last)
            }
        } else if (actionId === "download-offline" || actionId === "export-m4b") {
            openBookVoicesOffline(0)
        } else if (actionId === "toggle-theme") {
            if (readerOpen && readerLoader.loadedReader) {
                readerLoader.loadedReader.cycleTheme()
            } else {
                const order = Themes.order
                readingSettings.theme = order[(order.indexOf(readingSettings.theme) + 1) % order.length]
                toast.show(qsTr("%1 theme").arg(Themes.name(readingSettings.theme, AppTheme.omarchyAvailable)))
            }
        } else if (actionId === "settings") {
            settingsView.open ? settingsView.close() : settingsView.show()
        } else if (actionId === "ai-settings") {
            settingsView.show("intelligence")
        } else if (actionId === "fullscreen") {
            toggleFullScreen()
        } else if (actionId === "help") {
            helpVisible = !helpVisible
        } else if (actionId === "quit") {
            win.quitApp()
        } else if (readerOpen && readerLoader.loadedReader) {
            const rdr = readerLoader.loadedReader
            if (actionId === "search-book") {
                rdr.searchBar.show()
            } else if (actionId === "go-to") {
                goToTimer.restart()
            } else if (actionId === "contents") {
                rdr.showContents()
            } else if (actionId === "appearance") {
                rdr.showAppearance()
            } else if (actionId === "pdf-fit-page") {
                rdr.setPdfFit("page", true)
            } else if (actionId === "pdf-fit-width") {
                rdr.setPdfFit("width", true)
            } else if (actionId === "pdf-fit-actual") {
                rdr.setPdfFit("actual", true)
            } else if (actionId === "marks") {
                rdr.showMarks()
            } else if (actionId === "bookmark") {
                rdr.toggleBookmark()
            } else if (actionId === "companion-ask") {
                rdr.showCompanion("ask", true)
            } else if (actionId === "companion-prev") {
                rdr.showCompanion("recap", false)
                if (AppCompanion.feature !== "recap" || AppCompanion.problem !== "")
                    AppCompanion.recap()
            } else if (actionId === "companion-people") {
                rdr.showCompanion("whoswho", false)
                AppCompanion.whosWho()
            } else if (actionId === "voices") {
                rdr.showVoices(false)
            } else if (actionId === "export-notes-file") {
                const safeTitle = (AppReader.title || "notes").replace(/[\/\\:*?"<>|]/g, "_").trim() || "notes"
                AppPicker.chooseSaveFile(qsTr("Export notes"), safeTitle + ".md", qsTr("Markdown"), ["*.md"], "palette-export-notes")
            } else if (actionId === "copy-notes") {
                AppReader.copyText(AppMarks.markdown(AppReader.title, AppReader.author))
                toast.show(qsTr("Your marks are copied"))
            } else if (actionId === "close-book") {
                closeBook()
            }
        }
    }

    Connections {
        target: AppReader
        function onLocationChanged() {
            if (win.pendingJump && AppReader.relocationSeq > 0)
                win.flushPendingJump()
            if ((win.pendingListen || win.pendingVoicesOffline || win.pendingCompanionQuestion !== "") && AppReader.relocationSeq > 0)
                win.flushPendingReaderActions()
        }
    }
    Connections {
        target: AppCompanion
        function onOpenBookPassage(bookId, chapter, quote) {
            win.openBookPassage(bookId, chapter, quote)
        }
    }

    // --- Everywhere ------------------------------------------------------
    Shortcut {
        sequence: "Ctrl+K"
        context: Qt.ApplicationShortcut
        onActivated: commandPalette.open ? commandPalette.close()
                   : !win.readerOpen && libraryView.searchText !== "" ? commandPalette.search(libraryView.searchText)
                   : commandPalette.show()
    }
    Shortcut { sequence: "?"; context: Qt.ApplicationShortcut; enabled: !win.typing; onActivated: win.helpVisible = !win.helpVisible }
    Shortcut { sequence: "Q"; context: Qt.ApplicationShortcut; enabled: !win.typing && !win.overlayOpen; onActivated: win.quitApp() }
    Shortcut { sequence: "Ctrl+Q"; context: Qt.ApplicationShortcut; onActivated: win.quitApp() }
    Shortcut { sequence: "Ctrl+W"; context: Qt.ApplicationShortcut; onActivated: win.close() }
    Shortcut { sequences: ["F", "F11"]; context: Qt.ApplicationShortcut; enabled: !win.typing; onActivated: win.toggleFullScreen() }
    Shortcut {
        sequence: "Esc"
        context: Qt.ApplicationShortcut
        enabled: win.helpVisible || welcome.open || settingsView.open || libraryView.detailsOpen
                 || libraryView.foldersOpen || libraryView.statsOpen || libraryView.collectionDialogOpen
                 || libraryView.addUrlOpen || libraryView.catalogsOpen || commandPalette.open
        onActivated: {
            if (win.helpVisible)
                win.helpVisible = false
            else if (commandPalette.open)
                commandPalette.close()
            else if (welcome.open)
                welcome.close()
            else if (settingsView.open)
                settingsView.close()
            else if (libraryView.catalogsOpen)
                libraryView.closeCatalogs()
            else if (libraryView.addUrlOpen)
                libraryView.closeAddUrl()
            else if (libraryView.collectionDialogOpen)
                libraryView.closeCollectionDialog()
            else if (libraryView.statsOpen)
                libraryView.closeStats()
            else if (libraryView.foldersOpen)
                libraryView.closeFolders()
            else
                libraryView.closeDetails()
        }
    }
    Shortcut {
        sequence: "Ctrl+Shift+U"
        context: Qt.ApplicationShortcut
        enabled: !commandPalette.open && !settingsView.open && !welcome.open
        onActivated: {
            if (libraryView.addUrlOpen) {
                libraryView.closeAddUrl()
            } else {
                if (win.readerOpen)
                    win.closeBook()
                libraryView.openAddUrl("", false)
            }
        }
    }
    Shortcut {
        sequence: "Ctrl+Shift+O"
        context: Qt.ApplicationShortcut
        enabled: !commandPalette.open && !settingsView.open && !welcome.open
        onActivated: {
            if (libraryView.catalogsOpen) {
                libraryView.closeCatalogs()
            } else {
                if (win.readerOpen)
                    win.closeBook()
                libraryView.openCatalogs()
            }
        }
    }
    // Ctrl+Z undoes what a toast offers to; otherwise, while reading, the
    // last change to the book's marks.
    Shortcut {
        sequences: [StandardKey.Undo]
        context: Qt.ApplicationShortcut
        enabled: !win.typing
        onActivated: {
            if (toast.runAction())
                return
            if (win.readerOpen && readerLoader.loadedReader && AppMarks.canUndo) {
                const what = AppMarks.undoText
                AppMarks.undo()
                toast.show(qsTr("Undid: %1").arg(what))
            }
        }
    }
    Shortcut { sequences: ["Ctrl+,"]; context: Qt.ApplicationShortcut; onActivated: settingsView.open ? settingsView.close() : settingsView.show() }
    function showSettings(tab) { tab ? settingsView.show(tab) : settingsView.show() }
    function showAiSettings() { settingsView.show("intelligence") }

    // --- Library ---------------------------------------------------------
    Shortcut { sequence: "/"; context: Qt.ApplicationShortcut; enabled: win.libraryKeys; onActivated: libraryView.focusSearch() }
    Shortcut { sequence: "Ctrl+F"; context: Qt.ApplicationShortcut; enabled: !win.readerOpen && !win.overlayOpen; onActivated: libraryView.focusSearch() }
    Shortcut { sequence: "A"; context: Qt.ApplicationShortcut; enabled: win.libraryKeys; onActivated: AppPicker.chooseFolders() }
    Shortcut { sequence: "S"; context: Qt.ApplicationShortcut; enabled: win.libraryKeys && AppLibrary.bookCount > 0; onActivated: libraryView.cycleSort() }
    Shortcut { sequence: "G"; context: Qt.ApplicationShortcut; enabled: win.libraryKeys && AppLibrary.bookCount > 0; onActivated: libraryView.toggleGrouping() }
    Shortcut { sequence: "V"; context: Qt.ApplicationShortcut; enabled: win.libraryKeys && AppLibrary.bookCount > 0; onActivated: libraryView.toggleViewMode() }
    Shortcut { sequence: "Ctrl+B"; context: Qt.ApplicationShortcut; enabled: !win.readerOpen && !win.overlayOpen; onActivated: libraryView.toggleSidebar() }
    Shortcut { sequence: "I"; context: Qt.ApplicationShortcut; enabled: win.libraryKeys; onActivated: libraryView.showDetails(libraryView.currentRow) }
    Shortcut { sequence: "H"; context: Qt.ApplicationShortcut; enabled: win.libraryKeys; onActivated: libraryView.moveSelection("left") }
    Shortcut { sequence: "L"; context: Qt.ApplicationShortcut; enabled: win.libraryKeys; onActivated: libraryView.moveSelection("right") }
    Shortcut { sequence: "K"; context: Qt.ApplicationShortcut; enabled: win.libraryKeys; onActivated: libraryView.moveSelection("up") }
    Shortcut { sequence: "J"; context: Qt.ApplicationShortcut; enabled: win.libraryKeys; onActivated: libraryView.moveSelection("down") }
    Shortcut {
        sequence: "Space"
        context: Qt.ApplicationShortcut
        enabled: win.libraryKeys
        onActivated: {
            if (win.browsingLibrary && AppReader.open) {
                win.returnToPlayingBook()
                return
            }
            const last = AppLibrary.lastOpenedBook()
            if (last > 0)
                win.openBook(last)
            else
                toast.show(qsTr("Nothing to continue yet: pick a book and press ↵"))
        }
    }
    // Background audio controls while browsing the Library.
    Shortcut { sequence: "P"; context: Qt.ApplicationShortcut; enabled: !win.readerOpen && AppNarration.active && !win.typing && !win.overlayOpen; onActivated: AppNarration.toggle() }
    Shortcut { sequence: "Shift+P"; context: Qt.ApplicationShortcut; enabled: !win.readerOpen && AppNarration.active && !win.typing && !win.overlayOpen; onActivated: AppNarration.stop() }
    Shortcut { sequence: "Shift+Left"; context: Qt.ApplicationShortcut; enabled: !win.readerOpen && AppNarration.active && !win.typing && !win.overlayOpen; onActivated: AppNarration.skipSeconds(-15) }
    Shortcut { sequence: "Shift+Right"; context: Qt.ApplicationShortcut; enabled: !win.readerOpen && AppNarration.active && !win.typing && !win.overlayOpen; onActivated: AppNarration.skipSeconds(15) }
    Shortcut { sequence: "Media Play"; context: Qt.ApplicationShortcut; enabled: !win.readerOpen && AppNarration.active; onActivated: AppNarration.resume() }
    Shortcut { sequence: "Media Pause"; context: Qt.ApplicationShortcut; enabled: !win.readerOpen && AppNarration.active; onActivated: AppNarration.pause() }
    Shortcut { sequence: "Toggle Media Play/Pause"; context: Qt.ApplicationShortcut; enabled: !win.readerOpen && AppNarration.active; onActivated: AppNarration.toggle() }

    // Right-to-left languages mirror the window; the Translator sets the
    // application's layout direction.
    Item {
        id: root
        anchors.fill: parent
        LayoutMirroring.enabled: Qt.application.layoutDirection === Qt.RightToLeft
        LayoutMirroring.childrenInherit: true

        LibraryView {
            id: libraryView
            anchors.fill: parent
            hostWindow: win
            toastHost: toast
            readerOpen: win.readerOpen
            bottomClearance: libraryListenBar.active ? Math.round(libraryListenBar.height) + 28 : 0
            property real viewReveal: win.readerOpen ? 0 : 1
            Behavior on viewReveal {
                NumberAnimation {
                    duration: AppTheme.reducedMotion ? 90 : (win.readerOpen ? 180 : 220)
                    easing.type: Easing.OutCubic
                }
            }
            opacity: viewReveal
            scale: AppTheme.reducedMotion ? 1.0 : (0.985 + 0.015 * viewReveal)
            visible: viewReveal > 0.01
            enabled: !win.readerOpen
            focus: !win.readerOpen
            onOpenBook: (bookId) => win.openBook(bookId)
            onListenBook: (bookId) => win.openBookAndListen(bookId)
            onOfflineExportBook: (bookId) => win.openBookVoicesOffline(bookId)
            onPaletteRequested: (text) => text !== "" ? commandPalette.search(text) : commandPalette.show()
            onSettingsRequested: (tab) => tab ? settingsView.show(tab) : settingsView.show()
        }

        Loader {
            id: readerLoader
            anchors.fill: parent
            active: false
            readonly property EpubReader loadedReader: item as EpubReader
            property real readerReveal: win.readerOpen ? 1 : 0
            Behavior on readerReveal {
                NumberAnimation {
                    duration: AppTheme.reducedMotion ? 90 : (win.readerOpen ? 210 : 170)
                    easing.type: win.readerOpen ? Easing.OutCubic : Easing.OutQuad
                }
            }
            opacity: readerReveal
            visible: readerReveal > 0.01
            enabled: win.readerOpen
            sourceComponent: EpubReader {
                hostWindow: win
                toastHost: toast
                settings: readingSettings
                onboardingSettings: onboarding
                modalOpen: win.helpVisible || settingsView.open || welcome.open || commandPalette.open
                onCloseRequested: win.closeBook()
                onShowSettingsRequested: (tab) => tab ? settingsView.show(tab) : settingsView.show()
                onListenInBackgroundRequested: win.listenInBackground()
            }
        }

        // Persistent floating mini-player while browsing the Library with an
        // active audiobook/narration session (cover & title jump back in).
        Loader {
            id: libraryListenBar
            active: AppNarration.active && !win.readerOpen && AppReader.open
            readonly property ListenBar loadedBar: item as ListenBar
            height: loadedBar ? loadedBar.height : 0
            sourceComponent: ListenBar {
                parent: root
                z: 35
                hostWindow: win
                toastHost: toast
                showBookInfo: true
                look: ({ dark: !AppTheme.light })
                availableWidth: Math.max(320, root.width - 32)
                property real showProgress: (AppNarration.active && !win.readerOpen) ? 1 : 0
                Behavior on showProgress {
                    enabled: !AppTheme.reducedMotion
                    NumberAnimation { duration: 240; easing.type: Easing.OutQuart }
                }
                x: Math.round((root.width - width) / 2)
                y: Math.round((root.height - height - 14) + (1 - showProgress) * (height + 30))
                visible: showProgress > 0.005 && !settingsView.open && !welcome.open
                onOpenBookRequested: win.returnToPlayingBook()
                onFollowRequested: {
                    AppNarration.following = true
                    win.returnToPlayingBook()
                }
                onVoiceRequested: {
                    win.returnToPlayingBook()
                    if (readerLoader.loadedReader)
                        readerLoader.loadedReader.showVoices(false)
                }
                onListenInBackgroundRequested: win.listenInBackground()
            }
        }

        // Books and folders dropped anywhere join the library.
        DropArea {
            id: drop
            anchors.fill: parent
            keys: ["text/uri-list"]
            onDropped: (event) => {
                if (event.hasUrls) {
                    AppLibrary.addUrls(event.urls)
                    event.acceptProposedAction()
                }
            }
        }
        Rectangle {
            id: dropOverlay
            anchors.fill: parent
            opacity: drop.containsDrag ? 1 : 0
            visible: opacity > 0.01
            Accessible.role: Accessible.StaticText
            Accessible.name: qsTr("Drop books or folders to add them")
            Behavior on opacity {
                NumberAnimation { duration: AppTheme.reducedMotion ? 80 : 150; easing.type: Easing.OutCubic }
            }
            color: Ui.tint(AppTheme.ground, 0.88)
            border.width: 3
            border.color: AppTheme.accent
            z: 40
            Column {
                anchors.centerIn: parent
                spacing: 12
                scale: AppTheme.reducedMotion ? 1.0 : (0.96 + 0.04 * dropOverlay.opacity)
                Glyph { anchors.horizontalCenter: parent.horizontalCenter; width: 48; height: 48; path: Icons.plus; color: AppTheme.accentInk; stroke: 1.6 }
                Label {
                    text: qsTr("Drop books or folders to add them")
                    color: AppTheme.ink1
                    font.pixelSize: 18
                }
            }
        }

        // Above everything, settings included. Lift cleanly above the reader's
        // floating listening pill or bottom first-book keybar when visible.
        Toast {
            id: toast
            z: 70
            readonly property bool readerSurfaceVisible: win.readerOpen && !settingsView.open && !welcome.open
                                                         && !commandPalette.open && !win.helpVisible
            bottomClearance: !readerSurfaceVisible
                           ? (libraryListenBar.active && !settingsView.open && !welcome.open
                              ? Math.round(libraryListenBar.height) + 28 : 28)
                           : AppNarration.active
                             ? ((readerLoader.loadedReader && readerLoader.loadedReader.listenBar)
                                ? Math.round(readerLoader.loadedReader.listenBar.height) + 28
                                : 76)
                           : (readerLoader.loadedReader && readerLoader.loadedReader.firstBookTipsActive ? 116 : 28)
        }

        Loader {
            id: settingsView
            anchors.fill: parent
            z: 55
            property bool requestedOpen: false
            property bool animatingOut: false
            readonly property SettingsView loadedView: item as SettingsView
            readonly property bool open: loadedView ? loadedView.open : false
            active: requestedOpen || animatingOut
            Timer {
                id: settingsUnloadTimer
                interval: 0
                repeat: false
                onTriggered: {
                    if (!settingsView.open)
                        settingsView.animatingOut = false
                }
            }
            Connections {
                target: settingsView.loadedView
                function onVisibleChanged() {
                    if (settingsView.loadedView && !settingsView.loadedView.visible && !settingsView.open)
                        settingsUnloadTimer.restart()
                }
            }
            function show(which) {
                settingsUnloadTimer.stop()
                animatingOut = false
                requestedOpen = true
                if (loadedView)
                    loadedView.show(which)
            }
            function close() {
                if (loadedView)
                    loadedView.close()
                else
                    requestedOpen = false
            }
            sourceComponent: SettingsView {
                anchors.fill: parent
                hostWindow: win
                toastHost: toast
                libraryView: libraryView
                readingSettings: readingSettings
                listenSettings: listenSettings
                onShowWelcomeRequested: (mode) => welcome.show(mode)
                onDefaultSleepChanged: win.applyDefaultSleep()
                onClosed: {
                    settingsView.animatingOut = true
                    settingsView.requestedOpen = false
                    if (!settingsView.loadedView || !settingsView.loadedView.visible)
                        settingsUnloadTimer.restart()
                    if (win.readerOpen && readerLoader.loadedReader)
                        readerLoader.loadedReader.focusPage()
                    else
                        libraryView.focusGrid()
                }
            }
        }

        Loader {
            id: welcome
            anchors.fill: parent
            z: 58
            property bool requestedOpen: false
            property bool animatingOut: false
            readonly property Welcome loadedWelcome: item as Welcome
            readonly property bool open: loadedWelcome ? loadedWelcome.open : false
            active: requestedOpen || animatingOut
            Timer {
                id: welcomeUnloadTimer
                interval: 0
                repeat: false
                onTriggered: {
                    if (!welcome.open)
                        welcome.animatingOut = false
                }
            }
            Connections {
                target: welcome.loadedWelcome
                function onVisibleChanged() {
                    if (welcome.loadedWelcome && !welcome.loadedWelcome.visible && !welcome.open)
                        welcomeUnloadTimer.restart()
                }
            }
            function show(mode) {
                welcomeUnloadTimer.stop()
                animatingOut = false
                requestedOpen = true
                if (loadedWelcome)
                    loadedWelcome.show(mode)
            }
            function showWhatsNewIfAvailable(ver) {
                welcomeUnloadTimer.stop()
                animatingOut = false
                requestedOpen = true
                if (loadedWelcome && loadedWelcome.hasHighlightsFor(ver))
                    loadedWelcome.show("whatsnew")
                else
                    requestedOpen = false
            }
            function close() {
                if (loadedWelcome)
                    loadedWelcome.close()
                else
                    requestedOpen = false
            }
            sourceComponent: Welcome {
                anchors.fill: parent
                onAddBooks: AppPicker.chooseFolders()
                onBrowseCatalogs: {
                    if (win.readerOpen)
                        win.closeBook()
                    libraryView.openCatalogs()
                }
                onAddFromUrl: {
                    if (win.readerOpen)
                        win.closeBook()
                    libraryView.openAddUrl("", false)
                }
                onShowIntelligence: win.showAiSettings()
                onClosed: {
                    welcome.animatingOut = true
                    welcome.requestedOpen = false
                    if (!welcome.loadedWelcome || !welcome.loadedWelcome.visible)
                        welcomeUnloadTimer.restart()
                    if (win.readerOpen && readerLoader.loadedReader)
                        readerLoader.loadedReader.focusPage()
                    else
                        libraryView.focusGrid()
                }
            }
        }

        Loader {
            id: commandPalette
            anchors.fill: parent
            z: 59
            property bool requestedOpen: false
            property bool animatingOut: false
            readonly property CommandPalette loadedPalette: item as CommandPalette
            readonly property bool open: loadedPalette ? loadedPalette.open : false
            active: requestedOpen || animatingOut
            Timer {
                id: paletteUnloadTimer
                interval: 0
                repeat: false
                onTriggered: {
                    if (!commandPalette.open)
                        commandPalette.animatingOut = false
                }
            }
            Connections {
                target: commandPalette.loadedPalette
                function onVisibleChanged() {
                    if (commandPalette.loadedPalette && !commandPalette.loadedPalette.visible && !commandPalette.open)
                        paletteUnloadTimer.restart()
                }
            }
            function show() {
                paletteUnloadTimer.stop()
                animatingOut = false
                requestedOpen = true
                if (loadedPalette)
                    loadedPalette.show()
            }
            function search(text) {
                paletteUnloadTimer.stop()
                animatingOut = false
                requestedOpen = true
                if (loadedPalette)
                    loadedPalette.search(text)
            }
            function close() {
                if (loadedPalette)
                    loadedPalette.close()
                else
                    requestedOpen = false
            }
            sourceComponent: CommandPalette {
                anchors.fill: parent
                reading: win.readerOpen
                currentTheme: readingSettings.theme
                viewMode: libraryView.viewMode
                onOpenBook: (bookId) => win.openBook(bookId)
                onJumpChapter: (chapter, fragment) => {
                    if (win.readerOpen && readerLoader.loadedReader)
                        readerLoader.loadedReader.goTo({ chapter: chapter, fragment: fragment, instant: true })
                }
                onJumpMark: (bookId, chapter, offset) => win.jumpToMark(bookId, chapter, offset)
                onJumpTarget: (target) => {
                    if (win.readerOpen && readerLoader.loadedReader)
                        readerLoader.loadedReader.goTo(target)
                }
                onTriggerAction: (actionId) => win.runPaletteAction(actionId)
                onAskCompanion: (question) => win.askCompanion(question)
                onClosed: {
                    commandPalette.animatingOut = true
                    commandPalette.requestedOpen = false
                    if (!commandPalette.loadedPalette || !commandPalette.loadedPalette.visible)
                        paletteUnloadTimer.restart()
                    if (win.readerOpen && readerLoader.loadedReader)
                        readerLoader.loadedReader.focusPage()
                    else
                        libraryView.focusGrid()
                }
            }
        }

        Loader {
            id: helpOverlayLoader
            anchors.fill: parent
            z: 60
            property bool animatingOut: false
            readonly property HelpOverlay loadedHelp: item as HelpOverlay
            active: win.helpVisible || animatingOut
            Timer {
                id: helpUnloadTimer
                interval: 0
                repeat: false
                onTriggered: {
                    if (!win.helpVisible)
                        helpOverlayLoader.animatingOut = false
                }
            }
            Connections {
                target: win
                function onHelpVisibleChanged() {
                    if (win.helpVisible) {
                        helpUnloadTimer.stop()
                        helpOverlayLoader.animatingOut = false
                    } else if (helpOverlayLoader.loadedHelp) {
                        helpOverlayLoader.animatingOut = true
                        if (!helpOverlayLoader.loadedHelp.visible)
                            helpUnloadTimer.restart()
                    }
                }
            }
            Connections {
                target: helpOverlayLoader.loadedHelp
                function onVisibleChanged() {
                    if (!win.helpVisible && helpOverlayLoader.loadedHelp && !helpOverlayLoader.loadedHelp.visible)
                        helpUnloadTimer.restart()
                }
            }
            sourceComponent: HelpOverlay {
                anchors.fill: parent
                opacity: win.helpVisible ? 1 : 0
                visible: opacity > 0.01
                enabled: win.helpVisible
                Behavior on opacity {
                    NumberAnimation {
                        duration: AppTheme.reducedMotion ? 90 : (win.helpVisible ? 190 : 145)
                        easing.type: win.helpVisible ? Easing.OutCubic : Easing.OutQuad
                    }
                }
                reading: win.readerOpen
                onDismissed: win.helpVisible = false
            }
        }
    }

    // Window geometry persisted across sessions.
    Settings {
        id: windowSettings
        location: AppRuntime.settingsUrl
        category: "window"
        property int width: 1280
        property int height: 840
        property bool maximized: false
    }

    // Library view preferences persisted across sessions.
    Settings {
        id: librarySettings
        location: AppRuntime.settingsUrl
        category: "library"
        property string sortOrder: "recent"
        property bool grouped: true
        property string viewMode: "grid"
        property bool sidebarCollapsed: false
    }
    Connections {
        target: AppLibrary.works
        function onSortOrderChanged() { if (win.geometryReady) librarySettings.sortOrder = AppLibrary.works.sortOrder }
        function onGroupedChanged() { if (win.geometryReady) librarySettings.grouped = AppLibrary.works.grouped }
    }
    Connections {
        target: libraryView
        function onViewModeChanged() { if (win.geometryReady) librarySettings.viewMode = libraryView.viewMode }
        function onSidebarCollapsedChanged() { if (win.geometryReady) librarySettings.sidebarCollapsed = libraryView.sidebarCollapsed }
    }

    // What the reader has been shown: the welcome, the version they last
    // saw (for What's new), and the tips already given, once each.
    Settings {
        id: onboarding
        location: AppRuntime.settingsUrl
        category: "onboarding"
        property bool welcomed: false
        property string version: ""
        property var tips: []
    }
    // A tip, the first time something happens, and never again.
    function tip(id, text, hint) {
        if (onboarding.tips.indexOf(id) >= 0 || welcome.open)
            return
        onboarding.tips = onboarding.tips.concat([id])
        if (hint && hint !== "")
            toast.show(text, "", hint)
        else
            toast.show(text, qsTr("Got it"), () => {})
    }
    // A first launch is welcomed; a version bump only shows What's new when
    // that release has dedicated highlights (never showing stale bullets on
    // patch updates). Never pop over a CLI-opened book.
    function greet() {
        if (win.readerOpen)
            return
        const version = AppRuntime.version
        if (!onboarding.welcomed && AppLibrary.bookCount === 0) {
            welcome.show("welcome")
        } else if (onboarding.version !== "" && onboarding.version !== version) {
            welcome.showWhatsNewIfAvailable(version)
        }
        onboarding.welcomed = true
        onboarding.version = version
    }
    Timer {
        running: !AppRuntime.debugMode || Qt.application.arguments.indexOf("--greet") >= 0
        interval: 700
        onTriggered: win.greet()
    }

    // Default listening preferences kept alive from startup so sleep timers arm
    // even before Settings › Voices is ever opened.
    Settings {
        id: listenSettings
        location: AppRuntime.settingsUrl
        category: "listen"
        property string defaultSleep: "off"
    }

    // How pages look, kept between sessions in ~/.config/clothbound/settings.ini.
    Settings {
        id: readingSettings
        location: AppRuntime.settingsUrl
        category: "reading"
        property string theme: "paper"
        property string font: "Literata"
        property real fontScale: 1.15
        property real lineHeight: 1.62
        property string margins: "normal"
        property bool justify: true
        property bool hyphenate: true
        property bool dropCap: true
        property string layout: "auto"
        property bool animate: true
        property bool pageTurnSound: true
        property bool publisher: false
        property bool pdfCrop: true
        property bool pdfOriginalColors: false
        property string pdfFit: "page"
    }

    Connections {
        target: AppLibrary
        function onProblem(message) { toast.show(message) }
        function onBooksChanged() {
            if (AppLibrary.scanning && AppLibrary.bookCount > 0 && !win.readerOpen)
                win.tip("books-arriving", qsTr("Open any book while the rest arrive."), qsTr("Enter"))
        }
        function onScanFinished(added, updated) {
            if (added > 0)
                toast.show(qsTr("Added %n books", "", added))
        }
    }
    Connections {
        target: AppPicker
        function onChosen(urls) { AppLibrary.addUrls(urls) }
        function onSaveFileChosen(url, tag) {
            if (tag !== "palette-export-notes")
                return
            const saved = AppMarks.exportToFile(url.toString(), AppReader.title, AppReader.author, "obsidian")
            if (saved !== "")
                toast.show(qsTr("Saved notes to %1").arg(saved))
            else
                toast.show(qsTr("Could not save notes"))
        }
        function onFailed(message) { toast.show(message) }
    }
}
