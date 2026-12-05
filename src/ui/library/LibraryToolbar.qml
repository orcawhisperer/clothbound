pragma ComponentBehavior: Bound

import ClothboundCore
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../components"

import "../components/Icons.js" as Icons
import "../components/Ui.js" as Ui

// 52 px library toolbar: section title, stoppable scanning pill, Covers/List
// toggle, Sort menu, Format/Series filter menus (with scrollable series list),
// SearchBox, More actions menu, and Add button.
Item {
    id: bar

    property string viewMode: "grid"

    readonly property string activeCollectionName: {
        const cid = AppLibrary.works.collectionId
        if (cid <= 0)
            return ""
        const col = AppLibrary.collections.find(c => c.id === cid)
        return col ? col.name : qsTr("Collection")
    }
    readonly property string sectionTitle: {
        const w = AppLibrary.works
        if (w.searchText !== "")
            return qsTr("Search")
        if (w.collectionId !== 0)
            return bar.activeCollectionName
        if (w.statusFilter === "" && w.seriesFilter === "") {
            if (w.formatFilter === "epub")
                return qsTr("Books")
            if (w.formatFilter === "pdf")
                return qsTr("Papers & PDFs")
        }
        return w.statusFilter === "reading" ? qsTr("Reading")
             : w.statusFilter === "recent" ? qsTr("Recently added")
             : w.statusFilter === "articles" ? qsTr("Articles")
             : w.statusFilter === "want" ? qsTr("Want to read")
             : w.statusFilter === "finished" ? qsTr("Finished")
             : w.statusFilter === "downloaded" ? qsTr("Downloaded")
             : w.statusFilter === "audiobooks" ? qsTr("Audiobooks")
             : w.statusFilter === "listening" ? qsTr("Listening")
             : w.statusFilter === "unread" ? qsTr("Not started")
             : qsTr("All books")
    }

    readonly property bool searchActiveFocus: search.activeFocus
    readonly property string searchText: search.text
    readonly property bool menuOpen: sortMenu.opened || seriesMenu.opened || filterMenu.opened || moreMenu.opened

    signal toggleViewModeRequested()
    signal openStatsRequested()
    signal openFoldersRequested()
    signal openAddUrlRequested()
    signal openCatalogsRequested()
    signal openSettingsRequested()
    signal paletteRequested(string text)
    signal searchAccepted()
    signal searchEscaped()
    signal menuClosed()

    function focusSearch() { search.forceActiveFocus() }
    function clearSearch() {
        if (search.text !== "")
            search.text = ""
    }
    function sortLabel(order) {
        return order === "title" ? qsTr("Title")
             : order === "author" ? qsTr("Author")
             : order === "series" ? qsTr("Series")
             : order === "added" ? qsTr("Date added")
             : order === "progress" ? qsTr("Progress") : qsTr("Recent")
    }

    height: 52

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: 28
        anchors.rightMargin: 20
        spacing: 10

        Label {
            text: bar.sectionTitle
            color: AppTheme.ink1
            font.pixelSize: 15
            font.weight: Font.DemiBold
            font.letterSpacing: -0.15
            elide: Text.ElideRight
            Layout.maximumWidth: Math.max(120, bar.width * 0.3)
        }

        Item { Layout.fillWidth: true }

        // J2 right-aligned scanning progress pill with Stop action.
        Rectangle {
            visible: AppLibrary.scanning
            Layout.preferredHeight: 30
            Layout.preferredWidth: scanRow.implicitWidth + 18
            radius: Ui.radius(15, AppTheme.radius)
            color: Ui.tint(AppTheme.ink1, 0.06)
            Accessible.role: Accessible.StatusBar
            Accessible.name: scanStatusLbl.text

            Row {
                id: scanRow
                anchors.verticalCenter: parent.verticalCenter
                anchors.left: parent.left
                anchors.leftMargin: 12
                spacing: 10

                Item {
                    anchors.verticalCenter: parent.verticalCenter
                    width: 14
                    height: 14
                    Rectangle {
                        anchors.fill: parent
                        radius: 7
                        color: "transparent"
                        border.width: 2
                        border.color: Ui.tint(AppTheme.ink1, 0.15)
                    }
                    BusyIndicator {
                        anchors.fill: parent
                        padding: 0
                        running: AppLibrary.scanning
                    }
                }

                Label {
                    id: scanStatusLbl
                    anchors.verticalCenter: parent.verticalCenter
                    text: AppLibrary.scanTotal > 0
                          ? qsTr("Adding books · %1 of %2")
                                .arg(AppLibrary.scanDone.toLocaleString(Qt.locale(), "f", 0))
                                .arg(AppLibrary.scanTotal.toLocaleString(Qt.locale(), "f", 0))
                          : qsTr("Looking for books…")
                    color: AppTheme.ink1
                    font.pixelSize: 12
                    font.features: ({ "tnum": 1 })
                }

                AbstractButton {
                    id: stopScanBtn
                    anchors.verticalCenter: parent.verticalCenter
                    implicitHeight: 22
                    implicitWidth: stopLbl.implicitWidth + 16
                    hoverEnabled: true
                    focusPolicy: Qt.TabFocus
                    Accessible.role: Accessible.Button
                    Accessible.name: qsTr("Stop scanning")
                    onClicked: AppLibrary.cancelScan()

                    background: Rectangle {
                        radius: Ui.radius(11, AppTheme.radius)
                        color: stopScanBtn.pressed ? Ui.tint(AppTheme.ink1, 0.14)
                             : stopScanBtn.hovered ? Ui.tint(AppTheme.ink1, 0.09) : "transparent"
                        border.width: stopScanBtn.visualFocus ? 2 : 0
                        border.color: AppTheme.accent
                    }
                    contentItem: Label {
                        id: stopLbl
                        text: qsTr("Stop")
                        color: stopScanBtn.hovered ? AppTheme.ink1 : AppTheme.ink3
                        font.pixelSize: 12
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                }
            }
        }

        // Covers | List toggle
        Segmented {
            visible: AppLibrary.bookCount > 0
            compact: true
            model: [{ value: "grid", label: qsTr("Covers (V)"), glyph: Icons.grid },
                    { value: "list", label: qsTr("List (V)"), glyph: Icons.list }]
            current: bar.viewMode
            onActivated: bar.toggleViewModeRequested()
        }

        // Sort dropdown (Recent ▾); hidden on Recently added (always newest-first).
        AbstractButton {
            id: sortButton
            visible: AppLibrary.bookCount > 0 && AppLibrary.works.statusFilter !== "recent"
            Layout.preferredHeight: 28
            implicitWidth: sortRow.implicitWidth + 20
            hoverEnabled: true
            focusPolicy: Qt.TabFocus
            Accessible.role: Accessible.Button
            Accessible.name: qsTr("Sort order: %1").arg(bar.sortLabel(AppLibrary.works.sortOrder))
            background: Rectangle {
                radius: Ui.radius(7, AppTheme.radius)
                color: sortButton.pressed || sortMenu.opened ? AppTheme.fillPressed
                     : sortButton.hovered ? AppTheme.fill : "transparent"
                border.width: sortButton.visualFocus ? 2 : 0
                border.color: AppTheme.accent
            }
            contentItem: Item {
                Row {
                    id: sortRow
                    anchors.centerIn: parent
                    spacing: 6
                    Label {
                        anchors.verticalCenter: parent.verticalCenter
                        text: bar.sortLabel(AppLibrary.works.sortOrder)
                        color: AppTheme.ink2
                        font.pixelSize: 13
                    }
                    Glyph {
                        anchors.verticalCenter: parent.verticalCenter
                        width: 10
                        height: 10
                        stroke: 2.2
                        path: Icons.chevronDown
                        color: AppTheme.ink3
                    }
                }
            }
            onClicked: sortMenu.opened ? sortMenu.close() : sortMenu.open()
            ToolTip.visible: sortButton.hovered && !sortMenu.opened
            ToolTip.text: qsTr("Order (S)")
            ToolTip.delay: 600

            Popup {
                id: sortMenu
                y: sortButton.height + 6
                x: sortButton.width - width
                width: 220
                padding: 5
                focus: true
                onClosed: bar.menuClosed()
                contentItem: Column {
                    spacing: 1
                    Repeater {
                        model: ["recent", "title", "author", "series", "added", "progress"]
                        delegate: MenuRow {
                            id: sortOpt
                            required property string modelData
                            text: bar.sortLabel(sortOpt.modelData)
                            checked: AppLibrary.works.sortOrder === sortOpt.modelData
                            onClicked: { AppLibrary.works.sortOrder = sortOpt.modelData; sortMenu.close() }
                        }
                    }
                    MenuSeparator { width: parent.width }
                    MenuRow {
                        text: qsTr("Group editions")
                        hint: "G"
                        checked: AppLibrary.works.grouped
                        onClicked: { AppLibrary.works.grouped = !AppLibrary.works.grouped; sortMenu.close() }
                    }
                }
            }
        }

        // Format / series filter menu (with bounded scrollable series picker).
        IconButton {
            id: filterButton
            visible: AppLibrary.bookCount > 0
            glyph: Icons.filter
            active: AppLibrary.works.seriesFilter !== ""
                    || (AppLibrary.works.formatFilter !== "" && (AppLibrary.works.collectionId > 0 || AppLibrary.works.statusFilter !== ""))
            tip: qsTr("Filter by format or series")
            onClicked: filterMenu.opened ? filterMenu.close() : filterMenu.open()

            Popup {
                id: filterMenu
                y: filterButton.height + 6
                x: filterButton.width - width
                width: 220
                padding: 5
                focus: true
                onClosed: if (!seriesMenu.opened) bar.menuClosed()
                contentItem: Column {
                    spacing: 1
                    MenuRow { text: qsTr("Any format"); checked: AppLibrary.works.formatFilter === ""; onClicked: AppLibrary.works.formatFilter = "" }
                    MenuRow { text: qsTr("EPUB only"); checked: AppLibrary.works.formatFilter === "epub"; onClicked: AppLibrary.works.formatFilter = "epub" }
                    MenuRow { text: qsTr("PDF only"); checked: AppLibrary.works.formatFilter === "pdf"; onClicked: AppLibrary.works.formatFilter = "pdf" }
                    MenuSeparator { width: parent.width }
                    MenuRow {
                        text: AppLibrary.works.seriesFilter === "" ? qsTr("Series…")
                            : AppLibrary.works.seriesFilter === "*" ? qsTr("Books in a series") : AppLibrary.works.seriesFilter
                        checked: AppLibrary.works.seriesFilter !== ""
                        onClicked: {
                            filterMenu.close()
                            if (AppLibrary.works.seriesList.length > 0) {
                                seriesMenu.open()
                            } else {
                                AppLibrary.works.seriesFilter = AppLibrary.works.seriesFilter === "" ? "*" : ""
                            }
                        }
                    }
                }
            }

            // Scrollable series picker popup (bounded height for large libraries).
            Popup {
                id: seriesMenu
                y: filterButton.height + 6
                x: filterButton.width - width
                width: 248
                padding: 6
                focus: true
                onClosed: bar.menuClosed()
                contentItem: ColumnLayout {
                    width: seriesMenu.availableWidth
                    spacing: 2

                    MenuRow {
                        Layout.fillWidth: true
                        text: qsTr("All books in a series")
                        checked: AppLibrary.works.seriesFilter === "*"
                        onClicked: {
                            AppLibrary.works.seriesFilter = AppLibrary.works.seriesFilter === "*" ? "" : "*"
                            if (AppLibrary.works.seriesFilter !== "")
                                AppLibrary.works.sortOrder = "series"
                            seriesMenu.close()
                        }
                    }
                    MenuSeparator { Layout.fillWidth: true }
                    ListView {
                        id: seriesListView
                        Layout.fillWidth: true
                        Layout.preferredHeight: Math.min(280, Math.max(30, seriesListView.contentHeight))
                        clip: true
                        spacing: 1
                        boundsBehavior: Flickable.StopAtBounds
                        pixelAligned: true
                        model: AppLibrary.works.seriesList
                        Accessible.role: Accessible.List
                        Accessible.name: qsTr("Series list")
                        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
                        SmoothWheel { stepSize: 90 }
                        delegate: MenuRow {
                            id: seriesRow
                            required property string modelData
                            width: seriesListView.width
                            text: seriesRow.modelData
                            checked: AppLibrary.works.seriesFilter === seriesRow.modelData
                            onClicked: {
                                AppLibrary.works.seriesFilter = seriesRow.modelData
                                AppLibrary.works.sortOrder = "series"
                                seriesMenu.close()
                            }
                        }
                    }
                    Rectangle {
                        visible: AppLibrary.works.seriesFilter !== ""
                        Layout.fillWidth: true
                        Layout.preferredHeight: 1
                        color: AppTheme.hairline
                    }
                    MenuRow {
                        visible: AppLibrary.works.seriesFilter !== ""
                        Layout.fillWidth: true
                        text: qsTr("Show all books")
                        checked: false
                        onClicked: {
                            AppLibrary.works.seriesFilter = ""
                            seriesMenu.close()
                        }
                    }
                }
            }
        }

        // 260×30 Search box with clickable Ctrl K badge
        SearchBox {
            id: search
            Layout.preferredWidth: Math.min(260, Math.max(180, bar.width * 0.28))
            visible: AppLibrary.bookCount > 0
            placeholder: qsTr("Search books, authors, text")
            shortcutHint: "Ctrl K"
            onTextChanged: AppLibrary.works.searchText = search.text
            onPaletteRequested: bar.paletteRequested(search.text)
            onAccepted: bar.searchAccepted()
            onEscaped: bar.searchEscaped()
        }

        // More actions (Reading stats, Watched folders, Rescan, Add single books)
        IconButton {
            id: moreButton
            glyph: Icons.more
            tip: qsTr("More")
            onClicked: moreMenu.opened ? moreMenu.close() : moreMenu.open()

            Popup {
                id: moreMenu
                y: moreButton.height + 6
                x: moreButton.width - width
                width: 240
                padding: 5
                focus: true
                onClosed: bar.menuClosed()
                contentItem: Column {
                    spacing: 1
                    MenuRow { text: qsTr("Reading stats"); onClicked: { moreMenu.close(); bar.openStatsRequested() } }
                    MenuRow { text: qsTr("Watched folders…"); onClicked: { moreMenu.close(); bar.openFoldersRequested() } }
                    MenuRow { text: qsTr("Look for new books"); onClicked: { moreMenu.close(); AppLibrary.rescan() } }
                    MenuSeparator { width: parent.width }
                    MenuRow {
                        text: AppLibrary.works.collectionId > 0
                              ? qsTr("Add books to %1…").arg(bar.activeCollectionName)
                              : qsTr("Add books…")
                        onClicked: { moreMenu.close(); AppPicker.chooseBooks() }
                    }
                    MenuRow {
                        text: qsTr("Add from URL…")
                        hint: "Ctrl ⇧ U"
                        onClicked: { moreMenu.close(); bar.openAddUrlRequested() }
                    }
                    MenuRow {
                        text: qsTr("Browse catalogs…")
                        hint: "Ctrl ⇧ O"
                        onClicked: { moreMenu.close(); bar.openCatalogsRequested() }
                    }
                    MenuSeparator { width: parent.width }
                    MenuRow {
                        text: qsTr("Settings…")
                        hint: "Ctrl ,"
                        onClicked: { moreMenu.close(); bar.openSettingsRequested() }
                    }
                }
            }
        }

        TextButton {
            visible: AppLibrary.works.collectionId > 0
            size: "compact"
            glyph: Icons.plus
            text: qsTr("Add books")
            Accessible.role: Accessible.Button
            Accessible.name: qsTr("Add books to %1").arg(bar.activeCollectionName)
            onClicked: AppPicker.chooseBooks()
        }

        IconButton {
            visible: AppLibrary.works.collectionId === 0
            glyph: Icons.plus
            tip: qsTr("Add books or folders (A)")
            onClicked: AppPicker.chooseFolders()
        }
    }

    // Thin scan progress accent hairline along the toolbar bottom.
    Rectangle {
        visible: AppLibrary.scanning && AppLibrary.scanTotal > 0
        anchors.bottom: parent.bottom
        height: 2
        width: bar.width * (AppLibrary.scanTotal > 0 ? AppLibrary.scanDone / AppLibrary.scanTotal : 0)
        color: AppTheme.accent
        Behavior on width { enabled: !AppTheme.reducedMotion; NumberAnimation { duration: 200 } }
    }
    // Persistent hairline separator (01_library.html).
    Rectangle {
        anchors.bottom: parent.bottom
        width: bar.width
        height: 1
        color: AppTheme.hairline
    }
}
