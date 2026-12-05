pragma ComponentBehavior: Bound

import ClothboundCore
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../components"

import "../components/Format.js" as Format
import "../components/Icons.js" as Icons
import "../components/Ui.js" as Ui

// The library: 52 px toolbar, lazy GridView or ListView (never both at once),
// Continue shelf, J2 arriving skeletons, and cleanly unloaded modal sheets.
FocusScope {
    id: view

    property var hostWindow: null
    property var toastHost: null
    property bool readerOpen: false
    property string viewMode: "grid"
    property int statsRevision: 0
    property int pulsedBookId: 0
    property real bottomClearance: 0
    property real nowEpoch: Math.floor(Date.now() / 1000)
    property bool sidebarCollapsed: false
    property int pendingRowRestore: -1
    property int pendingSelectBookId: 0

    readonly property var continueBooks: AppLibrary.continueReading
    readonly property bool typing: toolbar.searchActiveFocus || collectionDialog.open || details.addingShelf
                                   || details.editingMetadata || view.addUrlOpen || view.catalogsOpen
    readonly property bool detailsOpen: details.open
    readonly property bool foldersOpen: foldersSheet.open
    readonly property bool statsOpen: statsSheet.open
    readonly property bool collectionDialogOpen: collectionDialog.open
    readonly property bool addUrlOpen: addUrlSheet.open
    readonly property bool catalogsOpen: catalogsSheet.open
    readonly property bool menuOpen: toolbar.menuOpen
    readonly property string searchText: toolbar.searchText
    readonly property int currentRow: booksViewLoader.instance ? booksViewLoader.instance.currentIndex : -1

    readonly property string activeCollectionName: toolbar.activeCollectionName
    readonly property string sectionTitle: toolbar.sectionTitle
    readonly property string booksCountSummary: {
        const _lang = AppTranslator.language
        const w = AppLibrary.works
        if (w.formatFilter === "pdf" && w.collectionId === 0 && w.statusFilter === "" && w.searchText === "")
            return qsTr("%n PDFs", "", w.count)
        const pdfs = AppLibrary.shelfCounts.pdf || 0
        const showPdfs = !w.hasActiveFilters && w.searchText === "" && pdfs > 0
        const base = w.grouped && !w.hasActiveFilters && w.searchText === ""
                     ? qsTr("%n books", "", AppLibrary.bookCount) : qsTr("%n books", "", w.count)
        return showPdfs ? (base + " · " + qsTr("%n PDFs", "", pdfs)) : base
    }
    readonly property bool showContinueShelf: view.continueBooks.length > 0 && AppLibrary.works.searchText === ""
                                              && AppLibrary.works.collectionId === 0 && AppLibrary.works.formatFilter === ""
                                              && AppLibrary.works.seriesFilter === ""
                                              && (AppLibrary.works.statusFilter === "" || AppLibrary.works.statusFilter === "reading")

    signal openBook(int bookId)
    signal listenBook(int bookId)
    signal offlineExportBook(int bookId)
    signal paletteRequested(string text)
    signal settingsRequested(string tab)

    function showToast(message) { if (view.toastHost) view.toastHost.show(message) }
    function showBookRemovedToast(bookId, titleText) { if (view.toastHost) view.toastHost.show(qsTr("Removed “%1” from the library").arg(titleText), qsTr("Undo"), () => AppLibrary.setHidden(bookId, false)) }
    function showFolderRemovedToast(removedPath, removedName) { if (view.toastHost) view.toastHost.show(qsTr("Removed %1").arg(removedName), () => AppLibrary.addFolder(removedPath)) }
    function toggleSidebar() { view.sidebarCollapsed = !view.sidebarCollapsed }
    function closeSheets() { foldersSheet.closeModal(); statsSheet.closeModal(); addUrlSheet.closeModal(); catalogsSheet.closeModal() }

    Timer { id: pulseTimer; interval: 2200; onTriggered: view.pulsedBookId = 0 }
    Timer { interval: 60000; repeat: true; running: view.visible; onTriggered: view.nowEpoch = Math.floor(Date.now() / 1000) }

    Connections {
        target: AppLibrary
        function onBooksChanged() { view.statsRevision++; view.nowEpoch = Math.floor(Date.now() / 1000) }
        function onReadingStatsChanged() { view.statsRevision++ }
        function onBooksAdded(firstBookId, count, firstTitle, targetCollectionId) {
            view.nowEpoch = Math.floor(Date.now() / 1000)
            if (view.readerOpen || (view.hostWindow !== null && Boolean(view.hostWindow.readerOpen))) return
            const col = targetCollectionId > 0 ? AppLibrary.collections.find(c => c.id === targetCollectionId) : null
            const title = firstTitle !== "" ? firstTitle : qsTr("book")
            if (count === 1)
                view.showToast(col ? qsTr("Added “%1” to %2").arg(title).arg(col.name) : qsTr("Added “%1”").arg(title))
            else if (count > 1)
                view.showToast(col ? qsTr("Added %1 books to %2").arg(count).arg(col.name) : qsTr("Added %n books", "", count))
            if (firstBookId > 0) {
                if (targetCollectionId > 0 && AppLibrary.works.collectionId === targetCollectionId && AppLibrary.works.rowOfBook(firstBookId) < 0) {
                    toolbar.clearSearch(); AppLibrary.works.clearFilters(); AppLibrary.works.collectionId = targetCollectionId
                }
                if (AppLibrary.works.rowOfBook(firstBookId) >= 0) {
                    view.select(firstBookId); view.pulsedBookId = firstBookId; pulseTimer.restart()
                }
            }
        }
    }

    function activate(row) {
        const work = AppLibrary.works.get(row)
        if (!work.key) return
        if (work.editions > 1 || work.problem !== "") details.showBook(work.bookId, work.key)
        else view.openBook(work.bookId)
    }
    function showDetails(row) { const work = AppLibrary.works.get(row); if (work.key) details.showBook(work.bookId, work.key) }
    function focusSearch() { toolbar.focusSearch() }
    function focusGrid() { if (booksViewLoader.instance) booksViewLoader.instance.forceActiveFocus(); else view.forceActiveFocus() }
    function scrollToBeginning() { if (booksViewLoader.instance) booksViewLoader.instance.positionViewAtBeginning() }
    function toggleViewMode() {
        view.pendingRowRestore = view.currentRow
        view.viewMode = view.viewMode === "grid" ? "list" : "grid"
        view.focusGrid()
        view.showToast(view.viewMode === "list" ? qsTr("List view") : qsTr("Cover grid"))
    }
    function cycleSort() {
        const orders = ["recent", "title", "author", "series", "added", "progress"]
        AppLibrary.works.sortOrder = orders[(orders.indexOf(AppLibrary.works.sortOrder) + 1) % orders.length]
        view.showToast(qsTr("Sorted by %1").arg(toolbar.sortLabel(AppLibrary.works.sortOrder).toLowerCase()))
    }
    function toggleGrouping() {
        AppLibrary.works.grouped = !AppLibrary.works.grouped
        view.showToast(AppLibrary.works.grouped ? qsTr("Editions of a work are shown together") : qsTr("Every edition is shown on its own"))
    }
    function moveSelection(key) {
        const v = booksViewLoader.instance
        if (!v || v.count === 0) return
        if (v.currentIndex < 0) v.currentIndex = 0
        else if (view.viewMode === "list") (key === "up" || key === "left") ? v.decrementCurrentIndex() : v.incrementCurrentIndex()
        else if (key === "left") v.moveCurrentIndexLeft()
        else if (key === "right") v.moveCurrentIndexRight()
        else if (key === "up") v.moveCurrentIndexUp()
        else if (key === "down") v.moveCurrentIndexDown()
        v.forceActiveFocus()
    }
    function closeDetails() { details.closeModal() }
    function openFolders() { view.closeSheets(); foldersSheet.openModal() }
    function closeFolders() { foldersSheet.closeModal() }
    function openStats() { view.closeSheets(); view.statsRevision++; statsSheet.openModal() }
    function closeStats() { statsSheet.closeModal() }
    function openAddUrl(initialUrl, fromBrowser) { view.closeSheets(); addUrlSheet.openUrl(initialUrl || "", Boolean(fromBrowser)) }
    function closeAddUrl() { addUrlSheet.closeModal() }
    function openCatalogs() { view.closeSheets(); catalogsSheet.openModal() }
    function closeCatalogs() { catalogsSheet.closeModal() }
    function closeCollectionDialog() { collectionDialog.closeModal() }
    function select(bookId) {
        const row = AppLibrary.works.rowOfBook(bookId)
        const v = booksViewLoader.instance
        if (row >= 0 && v) {
            v.currentIndex = row
            if (view.viewMode === "list") row === 0 ? v.positionViewAtBeginning() : v.positionViewAtIndex(row, ListView.Contain)
            else row < v.columns ? v.positionViewAtBeginning() : v.positionViewAtIndex(row, GridView.Contain)
            view.pendingSelectBookId = 0
        } else if (bookId > 0) view.pendingSelectBookId = bookId
        view.focusGrid()
    }

    Component.onCompleted: view.focusGrid()

    // --- Sidebar & Toolbar -----------------------------------------------
    LibrarySidebar {
        id: sidebar; z: 2
        anchors.top: parent.top; anchors.bottom: parent.bottom; anchors.left: parent.left
        collapsed: view.sidebarCollapsed; toastHost: view.toastHost
        onToggleRequested: view.toggleSidebar()
        onCreateCollection: collectionDialog.openCreate()
        onRenameCollection: (id, name) => collectionDialog.openRename(id, name)
        onAddBooksToCollection: (id) => { toolbar.clearSearch(); AppLibrary.works.clearFilters(); AppLibrary.works.collectionId = id; AppPicker.chooseBooks() }
        onBookDroppedOnCollection: (collectionId, collectionName) => {
            if (bookDragProxy.dragBookId > 0 && AppLibrary.addToCollection(bookDragProxy.dragBookId, collectionId)) {
                const title = bookDragProxy.dragBookTitle !== "" ? bookDragProxy.dragBookTitle : qsTr("book")
                view.showToast(qsTr("Added “%1” to %2").arg(title).arg(collectionName))
            }
        }
        onFilterNavigated: { toolbar.clearSearch(); view.scrollToBeginning() }
        onSettingsRequested: view.settingsRequested("")
        onCatalogsRequested: view.openCatalogs()
        onAddUrlRequested: view.openAddUrl("", false)
    }

    LibraryToolbar {
        id: toolbar
        anchors.top: parent.top; anchors.left: sidebar.right; anchors.right: parent.right
        viewMode: view.viewMode
        onToggleViewModeRequested: view.toggleViewMode()
        onOpenStatsRequested: view.openStats()
        onOpenFoldersRequested: view.openFolders()
        onOpenAddUrlRequested: view.openAddUrl("", false)
        onOpenCatalogsRequested: view.openCatalogs()
        onOpenSettingsRequested: view.settingsRequested("")
        onPaletteRequested: (text) => view.paletteRequested(text)
        onSearchAccepted: { const v = booksViewLoader.instance; if (v && v.count > 0) v.currentIndex = 0; view.focusGrid() }
        onSearchEscaped: view.focusGrid()
        onMenuClosed: view.focusGrid()
    }

    Item {
        id: contentArea
        anchors.top: toolbar.bottom; anchors.bottom: parent.bottom
        anchors.left: sidebar.right; anchors.right: parent.right
    }

    // Shared header for whichever view (grid or list) is currently loaded.
    component BooksHeader: Column {
        id: hdr
        property real inset: 12
        property bool listMode: false
        property bool hostVisible: true
        topPadding: hdr.listMode ? 24 : 28; bottomPadding: hdr.listMode ? 8 : 0; spacing: 0

        ContinueShelf {
            x: hdr.inset; width: hdr.width - hdr.inset * 2
            visible: view.showContinueShelf; height: visible ? implicitHeight : 0
            books: hdr.hostVisible && view.showContinueShelf ? view.continueBooks : []
            onOpen: (bookId) => view.openBook(bookId)
            onListen: (bookId) => view.listenBook(bookId)
            onLeaveDown: view.focusGrid()
        }
        Item { width: 1; height: view.showContinueShelf ? (hdr.listMode ? 28 : 32) : 0 }
        Item {
            x: hdr.inset; width: hdr.width - hdr.inset * 2
            visible: !hdr.listMode && AppLibrary.scanning && AppLibrary.bookCount > 0
            height: visible ? scanHintLabel.implicitHeight + 14 : 0
            Label {
                id: scanHintLabel; width: parent.width
                text: qsTr("Open any book while the rest arrive.")
                color: AppTheme.ink3; font.pixelSize: 13; elide: Text.ElideRight
            }
        }
        RowLayout {
            x: hdr.inset; width: hdr.width - hdr.inset * 2
            visible: hdr.listMode || view.showContinueShelf
            height: visible ? implicitHeight + (hdr.listMode ? 0 : 8) : 0
            spacing: 12
            Label {
                Layout.fillWidth: true
                text: hdr.listMode ? (AppLibrary.works.searchText !== "" ? qsTr("%n matches", "", AppLibrary.works.count) : view.sectionTitle) : qsTr("All books")
                color: AppTheme.ink1; font.pixelSize: 15; font.weight: Font.DemiBold
            }
            Label { text: view.booksCountSummary; color: AppTheme.ink4; font.pixelSize: 12; font.features: ({ "tnum": 1 }) }
        }
    }

    // --- Lazy GridView vs ListView (never both instantiated together) ----
    Loader {
        id: booksViewLoader
        anchors.top: toolbar.bottom; anchors.bottom: parent.bottom
        anchors.left: sidebar.right; anchors.right: parent.right
        active: AppLibrary.bookCount > 0
        readonly property var instance: booksViewLoader.item
        sourceComponent: view.viewMode === "list" ? listComponent : gridComponent
        onLoaded: {
            if (!booksViewLoader.instance) return
            if (view.pendingSelectBookId > 0) {
                const bid = view.pendingSelectBookId; view.pendingSelectBookId = 0; view.select(bid); return
            }
            if (view.pendingRowRestore >= 0 && view.pendingRowRestore < booksViewLoader.instance.count) {
                booksViewLoader.instance.currentIndex = view.pendingRowRestore; view.pendingRowRestore = -1
            }
        }
    }

    Component {
        id: gridComponent

        GridView {
            id: grid
            anchors.fill: parent; anchors.leftMargin: 16; anchors.rightMargin: 16
            clip: true; focus: true; keyNavigationEnabled: true; keyNavigationWraps: false
            boundsBehavior: Flickable.StopAtBounds
            maximumFlickVelocity: 4500
            flickDeceleration: 2200
            pixelAligned: true
            cacheBuffer: 480; currentIndex: -1

            readonly property int columns: Math.max(2, Math.floor((grid.width + 24) / 172))
            readonly property int pendingSlots: (AppLibrary.scanning && AppLibrary.scanTotal > AppLibrary.scanDone
                                                 && !AppLibrary.works.hasActiveFilters && AppLibrary.works.searchText === "")
                                                ? Math.min(grid.columns * 2, AppLibrary.scanTotal - AppLibrary.scanDone) : 0
            cellWidth: Math.floor(grid.width / grid.columns)
            cellHeight: Math.round((grid.cellWidth - 24) * 1.5) + 12 + 56
            model: AppLibrary.works
            Accessible.role: Accessible.List; Accessible.name: view.sectionTitle

            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
            SmoothWheel { stepSize: 165 }

            header: BooksHeader { width: grid.width; inset: 12; listMode: false; hostVisible: grid.visible }
            delegate: BookCard {
                id: gridCard
                nowEpoch: view.nowEpoch; highlighted: gridCard.bookId === view.pulsedBookId
                onActivated: view.activate(gridCard.index)
                onDetailsRequested: view.showDetails(gridCard.index)
                onDragStarted: (id, title, cover, format, sx, sy) => bookDragProxy.startDrag(id, title, cover, format, sx, sy)
                onDragMoved: (sx, sy) => bookDragProxy.moveDrag(sx, sy)
                onDragEnded: bookDragProxy.finishDrag()
            }
            footer: Item {
                width: grid.width
                readonly property int existingRows: grid.columns > 0 ? Math.ceil(grid.count / grid.columns) : 0
                readonly property int totalRows: grid.columns > 0 ? Math.ceil((grid.count + grid.pendingSlots) / grid.columns) : 0
                height: Math.max(24, (totalRows - existingRows) * grid.cellHeight + 24) + view.bottomClearance
            }
            Item {
                parent: grid.contentItem; visible: grid.pendingSlots > 0; z: 1
                Repeater {
                    model: grid.pendingSlots
                    delegate: SkeletonCard {
                        id: trailSkel; required property int index
                        readonly property int slot: grid.count + trailSkel.index
                        readonly property int colIndex: trailSkel.slot % grid.columns
                        readonly property bool rtlGrid: grid.effectiveLayoutDirection === Qt.RightToLeft || view.LayoutMirroring.enabled
                        x: (trailSkel.rtlGrid ? (grid.columns - 1 - trailSkel.colIndex) : trailSkel.colIndex) * grid.cellWidth
                        y: (grid.headerItem ? grid.headerItem.height : 0) + Math.floor(trailSkel.slot / grid.columns) * grid.cellHeight
                        width: grid.cellWidth
                    }
                }
            }
            Keys.onReturnPressed: view.activate(grid.currentIndex)
            Keys.onEnterPressed: view.activate(grid.currentIndex)
            onActiveFocusChanged: if (grid.activeFocus && grid.currentIndex < 0 && grid.count > 0) grid.currentIndex = 0
        }
    }

    Component {
        id: listComponent

        ListView {
            id: listView
            anchors.fill: parent; anchors.leftMargin: 24; anchors.rightMargin: 24
            clip: true; focus: true; keyNavigationEnabled: true; keyNavigationWraps: false
            boundsBehavior: Flickable.StopAtBounds
            maximumFlickVelocity: 4500
            flickDeceleration: 2200
            pixelAligned: true
            cacheBuffer: 420; spacing: 2; currentIndex: -1
            model: AppLibrary.works
            Accessible.role: Accessible.List; Accessible.name: view.sectionTitle

            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
            SmoothWheel { stepSize: 115 }
            footer: Item { width: listView.width; height: 24 + view.bottomClearance }
            header: BooksHeader { width: listView.width; inset: 4; listMode: true; hostVisible: listView.visible }

            delegate: Item {
                id: listRow
                required property int index
                required property int bookId
                required property string title
                required property string author
                required property string editionLine
                required property int editions
                required property string cover
                required property real progress
                required property bool finished
                required property string format
                required property string problem
                required property string series
                required property real seriesIndex
                required property int minutesLeft
                required property real addedAt

                readonly property bool selected: listRow.ListView.isCurrentItem && listView.activeFocus
                readonly property bool highlighted: listRow.bookId === view.pulsedBookId
                readonly property bool isNewArrival: !listRow.finished && listRow.progress <= 0 && listRow.addedAt > 0
                                                     && view.nowEpoch > 0 && (view.nowEpoch - listRow.addedAt) <= 172800
                width: listView.width; height: 68
                Accessible.role: Accessible.ListItem
                Accessible.selected: listRow.selected
                Accessible.name: [listRow.title, listRow.author, listRow.problem !== "" ? listRow.problem
                                  : listRow.finished ? qsTr("Finished")
                                  : listRow.progress > 0.005 ? qsTr("%1%").arg(Math.round(listRow.progress * 100).toLocaleString(Qt.locale(), "f", 0))
                                  : qsTr("Unread")].filter(s => s !== "").join(", ")

                Rectangle {
                    anchors.fill: parent; radius: Ui.radius(8, AppTheme.radius)
                    color: listRow.highlighted ? Ui.tint(AppTheme.accent, AppTheme.light ? 0.16 : 0.24)
                         : listRow.selected ? Ui.tint(AppTheme.accent, AppTheme.light ? 0.14 : 0.2)
                         : rowHover.hovered ? Ui.tint(AppTheme.ink1, 0.05) : "transparent"
                    border.width: listRow.highlighted ? 1.5 : (listRow.selected ? 1 : 0)
                    border.color: AppTheme.accent
                    Behavior on color { enabled: !AppTheme.reducedMotion; ColorAnimation { duration: 220 } }
                }

                RowLayout {
                    anchors.fill: parent; anchors.leftMargin: 10; anchors.rightMargin: 14; spacing: 14

                    CoverImage {
                        Layout.preferredWidth: 36; Layout.minimumWidth: 36; Layout.maximumWidth: 36
                        Layout.preferredHeight: 52; Layout.alignment: Qt.AlignVCenter
                        source: listRow.cover; title: listRow.title; author: listRow.author; format: listRow.format
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        Layout.preferredWidth: 0
                        Layout.alignment: Qt.AlignVCenter; spacing: 2

                        RowLayout {
                            Layout.fillWidth: true; Layout.minimumWidth: 0; Layout.preferredWidth: 0; spacing: 8
                            Label {
                                Layout.fillWidth: true; Layout.minimumWidth: 0; Layout.preferredWidth: 0
                                text: listRow.title; textFormat: Text.PlainText
                                color: listRow.problem !== "" ? AppTheme.ink3 : AppTheme.ink1
                                font.pixelSize: 14; font.weight: Font.Medium; elide: Text.ElideRight
                            }
                            Label {
                                visible: listRow.isNewArrival; text: qsTr("New")
                                color: AppTheme.accentInk; font.pixelSize: 10; font.weight: Font.DemiBold
                                leftPadding: 6; rightPadding: 6; topPadding: 1.5; bottomPadding: 1.5
                                background: Rectangle { radius: Ui.radius(8, AppTheme.radius); color: AppTheme.accentSoft }
                            }
                            Label {
                                visible: listRow.series !== ""; Layout.maximumWidth: 180
                                text: listRow.seriesIndex > 0
                                    ? (listRow.series + " #" + (Math.floor(listRow.seriesIndex) === listRow.seriesIndex ? Math.floor(listRow.seriesIndex) : listRow.seriesIndex))
                                    : listRow.series
                                textFormat: Text.PlainText; elide: Text.ElideRight; color: AppTheme.accentInk; font.pixelSize: 11
                                leftPadding: 7; rightPadding: 7; topPadding: 2; bottomPadding: 2
                                background: Rectangle { radius: Ui.radius(10, AppTheme.radius); color: Ui.tint(AppTheme.accent, 0.14) }
                            }
                        }

                        Label {
                            Layout.fillWidth: true; Layout.minimumWidth: 0; Layout.preferredWidth: 0
                            text: {
                                if (listRow.problem !== "") return listRow.problem
                                const parts = []
                                if (listRow.author !== "") parts.push(listRow.author)
                                if (listRow.editions > 1) parts.push(qsTr("%n editions", "", listRow.editions))
                                else if (listRow.editionLine !== "") parts.push(listRow.editionLine)
                                return parts.join(" · ")
                            }
                            textFormat: Text.PlainText; color: listRow.problem !== "" ? AppTheme.danger : AppTheme.ink3
                            font.pixelSize: 12; elide: Text.ElideRight
                        }
                    }

                    Label {
                        Layout.preferredWidth: 48
                        Layout.minimumWidth: 48
                        Layout.maximumWidth: 48
                        Layout.alignment: Qt.AlignVCenter; horizontalAlignment: Text.AlignHCenter
                        text: listRow.format.toUpperCase(); color: AppTheme.ink3
                        font.pixelSize: 10; font.weight: Font.Bold; font.letterSpacing: 0.5
                        leftPadding: 6; rightPadding: 6; topPadding: 3; bottomPadding: 3
                        background: Rectangle { radius: Ui.radius(4, AppTheme.radius); color: Ui.tint(AppTheme.ink1, 0.06) }
                    }

                    ColumnLayout {
                        Layout.preferredWidth: 112
                        Layout.minimumWidth: 112
                        Layout.maximumWidth: 112
                        Layout.alignment: Qt.AlignVCenter; spacing: 4
                        RowLayout {
                            Layout.fillWidth: true
                            Item { Layout.fillWidth: true }
                            Glyph { visible: listRow.finished; Layout.preferredWidth: 14; Layout.preferredHeight: 14; stroke: 2.3; path: Icons.check; color: AppTheme.accentInk }
                            Label {
                                text: {
                                    const _lang = AppTranslator.language
                                    if (listRow.finished) return qsTr("Finished")
                                    if (listRow.progress > 0.005) return qsTr("%1%").arg(Math.round(listRow.progress * 100).toLocaleString(Qt.locale(), "f", 0))
                                    return qsTr("Unread")
                                }
                                color: listRow.finished ? AppTheme.accentInk : AppTheme.ink2
                                font.pixelSize: 12; font.weight: listRow.finished ? Font.DemiBold : Font.Normal; font.features: ({ "tnum": 1 })
                            }
                        }
                        Rectangle {
                            visible: listRow.progress > 0.005 && !listRow.finished
                            Layout.fillWidth: true; Layout.preferredHeight: 4; radius: 2; color: Ui.tint(AppTheme.ink1, 0.10)
                            Rectangle { width: parent.width * listRow.progress; height: parent.height; radius: 2; color: AppTheme.accent }
                        }
                        Label {
                            visible: listRow.progress > 0.005 && !listRow.finished && listRow.minutesLeft > 0
                            Layout.alignment: Qt.AlignRight; text: Format.duration(listRow.minutesLeft)
                            color: AppTheme.ink4; font.pixelSize: 11; font.features: ({ "tnum": 1 })
                        }
                    }
                }

                HoverHandler { id: rowHover; cursorShape: Qt.PointingHandCursor }
                TapHandler { onTapped: { listView.currentIndex = listRow.index; view.activate(listRow.index) } }
                TapHandler { acceptedButtons: Qt.RightButton; onTapped: { listView.currentIndex = listRow.index; view.showDetails(listRow.index) } }
                DragHandler {
                    id: rowDrag; target: null; acceptedButtons: Qt.LeftButton
                    onActiveChanged: rowDrag.active
                        ? bookDragProxy.startDrag(listRow.bookId, listRow.title, listRow.cover, listRow.format, rowDrag.centroid.scenePosition.x, rowDrag.centroid.scenePosition.y)
                        : bookDragProxy.finishDrag()
                    onCentroidChanged: if (rowDrag.active) bookDragProxy.moveDrag(rowDrag.centroid.scenePosition.x, rowDrag.centroid.scenePosition.y)
                }
            }

            Keys.onReturnPressed: view.activate(listView.currentIndex)
            Keys.onEnterPressed: view.activate(listView.currentIndex)
            onActiveFocusChanged: if (listView.activeFocus && listView.currentIndex < 0 && listView.count > 0) listView.currentIndex = 0
        }
    }

    // Empty collection / shelf / filter / search state
    Column {
        id: emptyFilterState
        anchors.centerIn: contentArea; width: Math.min(420, contentArea.width - 48)
        visible: AppLibrary.bookCount > 0 && AppLibrary.works.count === 0; spacing: 12
        readonly property string emptyKind: {
            const w = AppLibrary.works
            if (w.searchText !== "") return "search"
            if (w.collectionId > 0 && w.statusFilter === "" && w.formatFilter === "" && w.seriesFilter === "") return "collection"
            if (w.collectionId === 0 && w.statusFilter === "recent") return "recent"
            if (w.collectionId === 0 && w.statusFilter === "articles") return "articles"
            if (w.collectionId === 0 && w.statusFilter === "" && w.formatFilter === "pdf") return "pdf"
            if (w.collectionId === 0 && w.statusFilter === "" && w.formatFilter === "epub") return "epub"
            return "filters"
        }
        Label {
            width: parent.width; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.Wrap
            text: emptyFilterState.emptyKind === "search" ? qsTr("No books match “%1”").arg(AppLibrary.works.searchText)
                : emptyFilterState.emptyKind === "collection" ? qsTr("No books in “%1” yet").arg(view.activeCollectionName)
                : emptyFilterState.emptyKind === "recent" ? qsTr("Nothing added in the last 14 days")
                : emptyFilterState.emptyKind === "articles" ? qsTr("No saved articles yet")
                : emptyFilterState.emptyKind === "pdf" ? qsTr("No papers or PDFs yet")
                : emptyFilterState.emptyKind === "epub" ? qsTr("No EPUB books yet") : qsTr("No books match these filters")
            color: AppTheme.ink1; font.pixelSize: 15; font.weight: Font.Medium
        }
        Label {
            width: parent.width; visible: emptyFilterState.emptyKind === "collection"
            horizontalAlignment: Text.AlignHCenter; wrapMode: Text.Wrap
            text: qsTr("Add files here, drop books on the window, or drag any cover onto this collection.")
            color: AppTheme.ink3; font.pixelSize: 13; lineHeight: 1.45
        }
        Row {
            anchors.horizontalCenter: parent.horizontalCenter; spacing: 8
            TextButton { visible: emptyFilterState.emptyKind === "articles"; primary: true; glyph: Icons.link; text: qsTr("Add from URL…"); onClicked: view.openAddUrl("", false) }
            TextButton {
                visible: emptyFilterState.emptyKind === "collection" || emptyFilterState.emptyKind === "pdf" || emptyFilterState.emptyKind === "epub"
                primary: true; glyph: Icons.plus; text: emptyFilterState.emptyKind === "pdf" ? qsTr("Add PDFs…") : qsTr("Add books…")
                onClicked: AppPicker.chooseBooks()
            }
            TextButton {
                visible: AppLibrary.works.hasActiveFilters
                text: (emptyFilterState.emptyKind !== "filters" && emptyFilterState.emptyKind !== "search") ? qsTr("Browse all books") : qsTr("Clear filters")
                onClicked: AppLibrary.works.clearFilters()
            }
        }
    }

    EmptyLibrary {
        anchors.centerIn: contentArea; visible: AppLibrary.bookCount === 0 && !AppLibrary.scanning
        onAddFolders: AppPicker.chooseFolders(); onAddBooks: AppPicker.chooseBooks()
        onBrowseCatalogs: view.openCatalogs(); onAddFromUrl: view.openAddUrl("", false)
    }

    Flow {
        id: firstArrivals
        anchors.fill: contentArea; anchors.leftMargin: 16; anchors.rightMargin: 16; anchors.topMargin: 16
        visible: AppLibrary.bookCount === 0 && AppLibrary.scanning; clip: true
        readonly property int columns: Math.max(2, Math.floor((firstArrivals.width + 24) / 172))
        readonly property real cell: Math.floor(firstArrivals.width / firstArrivals.columns)
        Repeater {
            model: firstArrivals.visible ? Math.min(18, Math.max(firstArrivals.columns * 2, AppLibrary.scanTotal)) : 0
            delegate: SkeletonCard { width: firstArrivals.cell }
        }
    }

    component SkeletonCard: Item {
        id: skel; height: Math.round((skel.width - 24) * 1.5) + 12 + 56
        Skeleton { anchors.left: parent.left; anchors.leftMargin: 12; y: 12; width: skel.width - 24; height: (skel.width - 24) * 1.5; radius: Ui.radius(5, AppTheme.radius) }
        Skeleton { anchors.left: parent.left; anchors.leftMargin: 12; y: (skel.width - 24) * 1.5 + 22; width: (skel.width - 24) * 0.78; height: 12; radius: Ui.radius(4, AppTheme.radius); shimmer: false }
        Skeleton { anchors.left: parent.left; anchors.leftMargin: 12; y: (skel.width - 24) * 1.5 + 40; width: (skel.width - 24) * 0.48; height: 10; radius: Ui.radius(4, AppTheme.radius); shimmer: false }
    }

    Rectangle {
        id: bookDragProxy
        property bool dragging: false
        property int dragBookId: 0
        property string dragBookTitle: ""
        property string dragBookCover: ""
        property string dragBookFormat: ""
        function startDrag(bookId, title, cover, format, sx, sy) {
            const p = view.mapFromItem(null, sx, sy)
            bookDragProxy.dragBookId = bookId; bookDragProxy.dragBookTitle = title
            bookDragProxy.dragBookCover = cover; bookDragProxy.dragBookFormat = format || ""
            bookDragProxy.x = p.x - bookDragProxy.width / 2; bookDragProxy.y = p.y - bookDragProxy.height / 2
            bookDragProxy.dragging = true
        }
        function moveDrag(sx, sy) {
            if (!bookDragProxy.dragging) return
            const p = view.mapFromItem(null, sx, sy)
            bookDragProxy.x = p.x - bookDragProxy.width / 2; bookDragProxy.y = p.y - bookDragProxy.height / 2
        }
        function finishDrag() {
            if (!bookDragProxy.dragging) return
            bookDragProxy.Drag.drop(); bookDragProxy.dragging = false; bookDragProxy.dragBookId = 0
        }
        visible: bookDragProxy.dragging; z: 30; width: Math.min(220, dragRow.implicitWidth + 20); height: 44
        radius: Ui.radius(10, AppTheme.radius); color: AppTheme.overlay
        border.width: 1.5; border.color: AppTheme.accent; opacity: 0.94
        Drag.active: bookDragProxy.dragging; Drag.keys: ["clothbound/book"]
        Drag.hotSpot.x: bookDragProxy.width / 2; Drag.hotSpot.y: bookDragProxy.height / 2
        Row {
            id: dragRow; anchors.verticalCenter: parent.verticalCenter; anchors.left: parent.left; anchors.leftMargin: 8; spacing: 8
            CoverImage { anchors.verticalCenter: parent.verticalCenter; width: 22; height: 32; source: bookDragProxy.dragBookCover; title: bookDragProxy.dragBookTitle; author: ""; format: bookDragProxy.dragBookFormat }
            Label { anchors.verticalCenter: parent.verticalCenter; width: Math.min(168, implicitWidth); text: bookDragProxy.dragBookTitle; textFormat: Text.PlainText; color: AppTheme.ink1; font.pixelSize: 12; font.weight: Font.Medium; elide: Text.ElideRight }
        }
    }

    // --- Modal Loaders (unloaded cleanly after close / exit transition) ---
    component ModalLoader: Loader {
        id: ml
        anchors.fill: parent
        property bool wantOpen: false
        property bool animatingOut: false
        active: ml.wantOpen || ml.animatingOut
        readonly property var instance: ml.item
        readonly property bool open: ml.instance ? Boolean(ml.instance.open) : false
        function openModal() { ml.wantOpen = true; ml.animatingOut = false; if (ml.instance) ml.instance.show() }
        function closeModal() { if (ml.instance) ml.instance.close(); ml.markClosed() }
        function markClosed() {
            ml.animatingOut = Boolean(ml.instance && ml.instance.visible)
            if (ml.animatingOut) ml.wantOpen = false
            else Qt.callLater(() => { if (!ml.open) { ml.wantOpen = false; ml.animatingOut = false } })
        }
        Connections {
            target: ml.instance
            function onVisibleChanged() {
                if (!ml.wantOpen && (!ml.instance || !ml.instance.visible))
                    Qt.callLater(() => { if (!ml.wantOpen) ml.animatingOut = false })
            }
        }
    }

    ModalLoader {
        id: details; z: 10
        readonly property bool addingShelf: details.instance ? Boolean(details.instance.addingShelf) : false
        readonly property bool editingMetadata: details.instance ? Boolean(details.instance.editingMetadata) : false
        function showBook(bookId, workKey) { details.wantOpen = true; details.animatingOut = false; if (details.instance) details.instance.show(bookId, workKey) }
        sourceComponent: BookDetails {
            anchors.fill: parent; toastHost: view.toastHost
            onRead: (bookId) => { details.closeModal(); view.openBook(bookId) }
            onListen: (bookId) => { details.closeModal(); view.listenBook(bookId) }
            onOfflineExport: (bookId) => { details.closeModal(); view.offlineExportBook(bookId) }
            onBookRemoved: (bookId, titleText) => view.showBookRemovedToast(bookId, titleText)
            onClosed: { details.markClosed(); view.focusGrid() }
        }
    }
    ModalLoader {
        id: foldersSheet; z: 15
        sourceComponent: LibraryFoldersSheet { toastHost: view.toastHost; onClosed: { foldersSheet.markClosed(); view.focusGrid() } }
    }
    ModalLoader {
        id: statsSheet; z: 16
        sourceComponent: LibraryStatsSheet { statsRevision: view.statsRevision; onClosed: { statsSheet.markClosed(); view.focusGrid() } }
    }
    ModalLoader {
        id: collectionDialog; z: 18
        function openCreate() { collectionDialog.wantOpen = true; collectionDialog.animatingOut = false; if (collectionDialog.instance) collectionDialog.instance.showCreate() }
        function openRename(id, name) { collectionDialog.wantOpen = true; collectionDialog.animatingOut = false; if (collectionDialog.instance) collectionDialog.instance.showRename(id, name) }
        sourceComponent: CollectionDialog {
            toastHost: view.toastHost
            onCreated: (collectionId, name) => { toolbar.clearSearch(); AppLibrary.works.searchText = ""; AppLibrary.works.clearFilters(); AppLibrary.works.collectionId = collectionId; view.scrollToBeginning() }
            onClosed: { collectionDialog.markClosed(); view.focusGrid() }
        }
    }
    ModalLoader {
        id: addUrlSheet; z: 45
        function openUrl(initialUrl, fromBrowser) {
            addUrlSheet.wantOpen = true; addUrlSheet.animatingOut = false
            if (addUrlSheet.instance) {
                if (fromBrowser) addUrlSheet.instance.showFromBrowser(initialUrl || "", -1)
                else addUrlSheet.instance.show(initialUrl || "", -1)
            }
        }
        sourceComponent: AddUrlSheet {
            anchors.fill: parent; toastHost: view.toastHost
            onImported: (bookId, title, kind) => {
                const label = title !== "" ? title : qsTr("book")
                view.showToast(kind === "article" ? qsTr("Saved article “%1”").arg(label) : qsTr("Added “%1”").arg(label))
                if (bookId > 0 && AppLibrary.works.rowOfBook(bookId) >= 0) {
                    view.select(bookId); view.pulsedBookId = bookId; pulseTimer.restart()
                }
            }
            onOpenBookRequested: (bookId) => view.openBook(bookId)
            onClosed: { addUrlSheet.markClosed(); if (view.enabled) view.focusGrid() }
        }
    }
    ModalLoader {
        id: catalogsSheet; z: 46
        sourceComponent: CatalogsSheet {
            anchors.fill: parent; targetCollectionId: AppLibrary.works.collectionId
            onOpenBook: (bookId) => { catalogsSheet.closeModal(); view.openBook(bookId) }
            onClosed: { catalogsSheet.markClosed(); if (view.enabled) view.focusGrid() }
        }
    }
}
