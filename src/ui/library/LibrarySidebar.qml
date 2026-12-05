pragma ComponentBehavior: Bound

import ClothboundCore
import QtCore
import QtQml
import QtQuick
import QtQuick.Controls
import ".."
import "../components"

import "../components/Icons.js" as Icons
import "../components/Ui.js" as Ui

// The library sidebar: Clothbound brand mark, core shelves, Listening (Downloaded &
// Audiobooks), color-swatched Collections, Online catalogs & URLs, transient J2
// watching card, and the Settings entry (with live intelligence status) at the foot.
// Ctrl+B folds it to a 60 px icon rail on a damped 350 ms transition; dragging the
// right border resizes it smoothly across [184..380] px and double-clicking resets.
Rectangle {
    id: side

    property bool collapsed: false
    property var toastHost: null
    readonly property real defaultExpandedWidth: 232
    readonly property real minExpandedWidth: 184
    readonly property real maxExpandedWidth: Math.min(380, side.parent && side.parent.width > 0 ? Math.max(240, Math.floor(side.parent.width * 0.42)) : 380)
    property real preferredExpandedWidth: side.defaultExpandedWidth
    readonly property real expandedWidth: Math.max(side.minExpandedWidth, Math.min(side.maxExpandedWidth, Math.round(side.preferredExpandedWidth)))
    readonly property real railWidth: 60
    readonly property bool resizing: resizeHandle.active
    property bool widthAnimReady: false
    property Settings persistedSettings: null

    signal toggleRequested()
    signal createCollection()
    signal renameCollection(int id, string name)
    signal addBooksToCollection(int id)
    signal bookDroppedOnCollection(int collectionId, string collectionName)
    signal filterNavigated()
    signal settingsRequested()
    signal catalogsRequested()
    signal addUrlRequested()

    function loadPersistedWidth() {
        if (!side.persistedSettings)
            return
        const raw = side.persistedSettings.value("sidebarWidth", side.defaultExpandedWidth)
        const saved = Number(raw)
        if (isFinite(saved) && saved > 0)
            side.preferredExpandedWidth = Math.max(side.minExpandedWidth, Math.min(380, Math.round(saved)))
    }
    function persistWidth(w) {
        if (!side.persistedSettings)
            return
        side.persistedSettings.setValue("sidebarWidth", Math.round(w))
        side.persistedSettings.sync()
    }

    Instantiator {
        active: AppRuntime.settingsUrl.toString() !== ""
        delegate: Settings {
            id: sidebarSettings
            location: AppRuntime.settingsUrl
            category: "library"
            Component.onCompleted: {
                side.persistedSettings = sidebarSettings
                side.loadPersistedWidth()
            }
            Component.onDestruction: {
                if (side.persistedSettings === sidebarSettings)
                    side.persistedSettings = null
            }
        }
    }

    Component.onCompleted: Qt.callLater(() => { side.widthAnimReady = true })
    onCollapsedChanged: {
        if (side.collapsed) {
            resizeHandle.active = false
            resizeHandle.moved = false
        }
    }

    readonly property var works: AppLibrary.works
    readonly property var counts: AppLibrary.shelfCounts
    readonly property bool emptyLibrary: AppLibrary.bookCount === 0
    readonly property bool onShelf: side.works.collectionId === 0 && side.works.formatFilter === "" && side.works.seriesFilter === ""
    readonly property bool onFormatShelf: side.works.collectionId === 0 && side.works.statusFilter === "" && side.works.seriesFilter === ""
    readonly property bool showListeningSection: (side.counts.downloaded || 0) > 0 || (side.counts.audiobooks || 0) > 0
                                                 || side.works.statusFilter === "downloaded" || side.works.statusFilter === "audiobooks"

    function showShelf(status) {
        side.filterNavigated()
        side.works.clearFilters()
        side.works.statusFilter = status
    }
    function showFormat(format) {
        side.filterNavigated()
        side.works.clearFilters()
        side.works.formatFilter = format
    }
    function showCollection(id) {
        side.filterNavigated()
        side.works.clearFilters()
        side.works.collectionId = id
    }
    function shortFolder(path) {
        if (!path)
            return ""
        return path.replace(/^\/home\/[^/]+/, "~")
    }
    function deleteCollectionItem(col) {
        if (!col)
            return
        AppLibrary.deleteCollection(col.id)
        if (side.toastHost)
            side.toastHost.show(qsTr("Deleted “%1”").arg(col.name))
    }
    function openCollectionMenu(col, anchorItem) {
        if (!col)
            return
        collectionMenu.target = col
        if (anchorItem)
            collectionMenu.popup(anchorItem, Math.max(0, anchorItem.width - 12), anchorItem.height)
        else
            collectionMenu.popup()
    }

    width: side.collapsed ? side.railWidth : side.expandedWidth
    Behavior on width {
        enabled: side.widthAnimReady && !side.resizing && !AppTheme.reducedMotion
        NumberAnimation { duration: 350; easing.type: Easing.OutQuart }
    }
    color: AppTheme.sidebar

    Rectangle {
        anchors.right: parent.right
        width: 1
        height: parent.height
        color: AppTheme.hairline
    }

    // Subtle 8 px drag-resize sash straddling the right divider border; invisible
    // at rest, softly illuminates on hover/drag, double-click resets to default.
    MouseArea {
        id: resizeHandle
        property bool active: false
        property bool moved: false
        property real startParentX: 0
        property real startWidth: side.defaultExpandedWidth

        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.right: parent.right
        anchors.rightMargin: -4
        width: 8
        z: 20
        visible: !side.collapsed
        enabled: !side.collapsed
        hoverEnabled: true
        acceptedButtons: Qt.LeftButton
        cursorShape: Qt.SizeHorCursor

        onPressed: (mouse) => {
            if (!side.parent || side.collapsed)
                return
            const pt = resizeHandle.mapToItem(side.parent, mouse.x, mouse.y)
            resizeHandle.startParentX = pt.x
            resizeHandle.startWidth = Math.max(side.minExpandedWidth, Math.min(side.maxExpandedWidth, side.width))
            resizeHandle.moved = false
            resizeHandle.active = true
        }
        onPositionChanged: (mouse) => {
            if (!resizeHandle.active || !resizeHandle.pressed || !side.parent || side.collapsed)
                return
            const pt = resizeHandle.mapToItem(side.parent, mouse.x, mouse.y)
            const delta = side.LayoutMirroring.enabled ? (resizeHandle.startParentX - pt.x) : (pt.x - resizeHandle.startParentX)
            if (!resizeHandle.moved && Math.abs(delta) < 1)
                return
            resizeHandle.moved = true
            const clamped = Math.max(side.minExpandedWidth, Math.min(side.maxExpandedWidth, Math.round(resizeHandle.startWidth + delta)))
            side.preferredExpandedWidth = clamped
        }
        onReleased: {
            if (!resizeHandle.active)
                return
            const didMove = resizeHandle.moved
            resizeHandle.active = false
            resizeHandle.moved = false
            if (didMove)
                side.persistWidth(side.expandedWidth)
        }
        onCanceled: {
            if (!resizeHandle.active)
                return
            const didMove = resizeHandle.moved
            resizeHandle.active = false
            resizeHandle.moved = false
            if (didMove)
                side.persistWidth(side.expandedWidth)
        }
        onDoubleClicked: {
            resizeHandle.active = false
            resizeHandle.moved = false
            const target = Math.max(side.minExpandedWidth, Math.min(side.maxExpandedWidth, side.defaultExpandedWidth))
            side.preferredExpandedWidth = target
            side.persistWidth(target)
        }

        Rectangle {
            anchors.horizontalCenter: parent.horizontalCenter
            y: 0
            width: 2
            height: parent.height
            color: AppTheme.accent
            opacity: resizeHandle.active ? 0.8 : (resizeHandle.containsMouse ? 0.45 : 0)
            Behavior on opacity {
                enabled: !AppTheme.reducedMotion
                NumberAnimation { duration: 120; easing.type: Easing.OutCubic }
            }
        }
    }

    // One row of the sidebar: a glyph (or 10×10 color swatch), a label, and an
    // optional tabular count; collapses cleanly into a centered icon with tooltip.
    component ShelfRow: AbstractButton {
        id: row
        property string glyph
        property color swatchColor: "transparent"
        property int count: -1
        property bool current: false
        property bool muted: false
        property bool dropTarget: false
        property bool reserveActionSlot: false
        signal contextRequested()

        width: side.width - 20
        x: 10
        height: 30
        hoverEnabled: true
        focusPolicy: Qt.TabFocus
        Accessible.role: Accessible.ListItem
        Accessible.name: row.text
        Accessible.selected: row.current

        background: Rectangle {
            radius: Ui.radius(7, AppTheme.radius)
            color: row.dropTarget ? AppTheme.accentSoft
                 : row.current ? AppTheme.accentSoft
                 : row.pressed ? AppTheme.fillPressed
                 : row.hovered ? AppTheme.fill : "transparent"
            border.width: row.visualFocus ? 2 : (row.dropTarget ? 1.5 : 0)
            border.color: AppTheme.accent
        }
        contentItem: Item {
            Glyph {
                id: icon
                visible: row.swatchColor.a === 0 && row.glyph !== ""
                anchors.left: parent.left
                anchors.leftMargin: side.collapsed ? (row.width - width) / 2 : 10
                anchors.verticalCenter: parent.verticalCenter
                width: 16
                height: 16
                stroke: 1.7
                path: row.glyph
                color: row.current ? AppTheme.accentInk : (row.muted ? AppTheme.ink4 : AppTheme.ink3)
            }
            Rectangle {
                id: swatch
                visible: row.swatchColor.a > 0
                anchors.left: parent.left
                anchors.leftMargin: side.collapsed ? (row.width - width) / 2 : 13
                anchors.verticalCenter: parent.verticalCenter
                width: 10
                height: 10
                radius: Ui.radius(3, AppTheme.radius)
                color: row.swatchColor
            }
            Label {
                anchors.left: parent.left
                anchors.leftMargin: 36
                anchors.right: countLabel.visible ? countLabel.left : parent.right
                anchors.rightMargin: row.reserveActionSlot ? 32 : 8
                anchors.verticalCenter: parent.verticalCenter
                visible: !side.collapsed
                text: row.text
                color: row.current ? AppTheme.ink1 : (row.muted ? AppTheme.ink4 : AppTheme.ink2)
                font.pixelSize: 13
                font.weight: row.current ? Font.Medium : Font.Normal
                elide: Text.ElideRight
            }
            Label {
                id: countLabel
                anchors.right: parent.right
                anchors.rightMargin: 10
                anchors.verticalCenter: parent.verticalCenter
                visible: !side.collapsed && row.count >= 0 && !row.reserveActionSlot
                text: row.count >= 0 ? row.count.toLocaleString(Qt.locale(), "f", 0) : ""
                color: row.current ? AppTheme.ink3 : AppTheme.ink4
                font.pixelSize: 13
                font.features: ({ "tnum": 1 })
            }
        }
        TapHandler {
            acceptedButtons: Qt.RightButton
            onTapped: row.contextRequested()
        }
        ToolTip.visible: side.collapsed && row.hovered
        ToolTip.text: row.count >= 0 ? qsTr("%1 · %2").arg(row.text).arg(row.count) : row.text
        ToolTip.delay: 300
    }

    // Sentence-case section label (11/600, +0.02em) — collapses to a subtle rule.
    component GroupLabel: Item {
        id: groupLbl
        property alias text: label.text
        property bool compact: false
        width: side.width
        height: side.collapsed ? (groupLbl.compact ? 6 : 18) : (groupLbl.compact ? 24 : 38)
        Label {
            id: label
            anchors.left: parent.left
            anchors.leftMargin: 20
            anchors.right: parent.right
            anchors.rightMargin: 16
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 6
            visible: !side.collapsed
            color: AppTheme.ink4
            font.pixelSize: 11
            font.weight: Font.DemiBold
            font.letterSpacing: 0.22
            elide: Text.ElideRight
        }
        Rectangle {
            visible: side.collapsed && !groupLbl.compact
            anchors.centerIn: parent
            width: 20
            height: 1
            color: AppTheme.hairline
        }
    }

    // --- Header: folded-page mark, Inter 14/600 wordmark, collapse btn ---
    Item {
        id: header
        width: parent.width
        height: 54
        clip: true

        Row {
            anchors.left: parent.left
            anchors.leftMargin: 18
            anchors.verticalCenter: parent.verticalCenter
            spacing: 9
            visible: !side.collapsed
            opacity: side.width > side.expandedWidth - 40 ? 1 : 0

            ClothboundMark {
                anchors.verticalCenter: parent.verticalCenter
                size: 20
            }
            Label {
                anchors.verticalCenter: parent.verticalCenter
                width: Math.min(implicitWidth, Math.max(0, header.width - 18 - 20 - 9 - 28 - 18))
                text: "Clothbound"
                color: AppTheme.ink1
                font.pixelSize: 14
                font.weight: Font.DemiBold
                font.letterSpacing: -0.14
                elide: Text.ElideRight
            }
        }

        IconButton {
            anchors.verticalCenter: parent.verticalCenter
            anchors.left: parent.left
            anchors.leftMargin: side.collapsed ? (side.width - width) / 2 : side.width - width - 10
            width: 28
            height: 28
            glyph: Icons.sidebar
            tone: AppTheme.ink3
            tip: side.collapsed ? qsTr("Show sidebar (Ctrl+B)") : qsTr("Hide sidebar (Ctrl+B)")
            onClicked: side.toggleRequested()
        }
    }

    Flickable {
        id: scroller
        anchors.top: header.bottom
        anchors.topMargin: 4
        anchors.bottom: footerCol.top
        anchors.bottomMargin: 8
        width: parent.width
        contentHeight: column.implicitHeight + 12
        boundsBehavior: Flickable.StopAtBounds
        maximumFlickVelocity: 4000
        flickDeceleration: 2200
        pixelAligned: true
        clip: true
        ScrollBar.vertical: ScrollBar {}
        SmoothWheel { stepSize: 105 }

        Column {
            id: column
            width: scroller.width
            spacing: 1

            GroupLabel {
                compact: true
                text: qsTr("Library")
            }
            ShelfRow {
                text: qsTr("All")
                glyph: Icons.books
                count: side.counts.all || 0
                current: side.onShelf && side.works.statusFilter === ""
                onClicked: side.showShelf("")
            }
            ShelfRow {
                text: qsTr("Reading")
                glyph: Icons.bookOpen
                count: side.emptyLibrary ? -1 : (side.counts.reading || 0)
                muted: side.emptyLibrary
                current: side.onShelf && side.works.statusFilter === "reading"
                onClicked: side.showShelf("reading")
            }
            ShelfRow {
                text: qsTr("Recently added")
                glyph: Icons.tray
                count: side.emptyLibrary ? -1 : (side.counts.recent || 0)
                muted: side.emptyLibrary
                current: side.onShelf && side.works.statusFilter === "recent"
                onClicked: side.showShelf("recent")
            }
            ShelfRow {
                text: qsTr("Books")
                glyph: Icons.book
                count: side.emptyLibrary ? -1 : (side.counts.epub || 0)
                muted: side.emptyLibrary
                current: side.onFormatShelf && side.works.formatFilter === "epub"
                onClicked: side.showFormat("epub")
            }
            ShelfRow {
                text: qsTr("Papers & PDFs")
                glyph: Icons.page
                count: side.emptyLibrary ? -1 : (side.counts.pdf || 0)
                muted: side.emptyLibrary
                current: side.onFormatShelf && side.works.formatFilter === "pdf"
                onClicked: side.showFormat("pdf")
            }
            ShelfRow {
                visible: !side.emptyLibrary && ((side.counts.articles || 0) > 0 || side.works.statusFilter === "articles")
                text: qsTr("Articles")
                glyph: Icons.article
                count: side.counts.articles || 0
                current: side.onShelf && side.works.statusFilter === "articles"
                onClicked: side.showShelf("articles")
            }
            ShelfRow {
                text: qsTr("Finished")
                glyph: Icons.checkCircle
                count: side.emptyLibrary ? -1 : (side.counts.finished || 0)
                muted: side.emptyLibrary
                current: side.onShelf && side.works.statusFilter === "finished"
                onClicked: side.showShelf("finished")
            }
            ShelfRow {
                visible: !side.emptyLibrary && ((side.counts.want || 0) > 0 || side.works.statusFilter === "want")
                text: qsTr("Want to read")
                glyph: Icons.bookmark
                count: side.counts.want || 0
                current: side.onShelf && side.works.statusFilter === "want"
                onClicked: side.showShelf("want")
            }

            // Listening section: shown only when downloaded audio or audiobooks exist.
            GroupLabel {
                visible: !side.emptyLibrary && side.showListeningSection
                text: qsTr("Listening")
            }
            ShelfRow {
                visible: !side.emptyLibrary && ((side.counts.downloaded || 0) > 0 || side.works.statusFilter === "downloaded")
                text: qsTr("Downloaded")
                glyph: Icons.download
                count: side.counts.downloaded || 0
                current: side.onShelf && side.works.statusFilter === "downloaded"
                onClicked: side.showShelf("downloaded")
            }
            ShelfRow {
                visible: !side.emptyLibrary && ((side.counts.audiobooks || 0) > 0 || side.works.statusFilter === "audiobooks")
                text: qsTr("Audiobooks")
                glyph: Icons.headphones
                count: side.counts.audiobooks || 0
                current: side.onShelf && side.works.statusFilter === "audiobooks"
                onClicked: side.showShelf("audiobooks")
            }

            // Collections section: color swatches, drag-drop targets, + New collection.
            GroupLabel {
                visible: !side.emptyLibrary || AppLibrary.collections.length > 0
                text: qsTr("Collections")
            }
            Repeater {
                model: AppLibrary.collections
                delegate: ShelfRow {
                    id: colRow
                    required property var modelData
                    text: colRow.modelData.name
                    swatchColor: Ui.collectionColor(colRow.modelData.name)
                    count: colRow.modelData.count
                    current: side.works.collectionId === colRow.modelData.id
                    dropTarget: colDrop.containsDrag
                    reserveActionSlot: colMoreBtn.visible
                    onClicked: side.showCollection(colRow.modelData.id)
                    onContextRequested: side.openCollectionMenu(colRow.modelData, colRow)
                    Keys.onPressed: (event) => {
                        if (event.key === Qt.Key_F2) {
                            side.renameCollection(colRow.modelData.id, colRow.modelData.name)
                            event.accepted = true
                        } else if (event.key === Qt.Key_Delete) {
                            side.deleteCollectionItem(colRow.modelData)
                            event.accepted = true
                        } else if (event.key === Qt.Key_Menu
                                   || (event.key === Qt.Key_F10 && (event.modifiers & Qt.ShiftModifier))) {
                            side.openCollectionMenu(colRow.modelData, colRow)
                            event.accepted = true
                        }
                    }
                    IconButton {
                        id: colMoreBtn
                        visible: !side.collapsed && (colRow.hovered || colRow.activeFocus || colMoreBtn.activeFocus)
                        anchors.right: parent.right
                        anchors.rightMargin: 4
                        anchors.verticalCenter: parent.verticalCenter
                        width: 24
                        height: 24
                        tabFocusable: true
                        glyph: Icons.more
                        tone: AppTheme.ink3
                        tip: qsTr("Collection actions (F2 rename · Del delete)")
                        Accessible.name: qsTr("Actions for %1").arg(colRow.modelData.name)
                        onClicked: side.openCollectionMenu(colRow.modelData, colMoreBtn)
                    }
                    DropArea {
                        id: colDrop
                        anchors.fill: parent
                        keys: ["clothbound/book", "text/uri-list"]
                        onDropped: (drop) => {
                            if (drop.hasUrls && drop.urls.length > 0) {
                                AppLibrary.addUrlsToCollection(drop.urls, colRow.modelData.id)
                                drop.acceptProposedAction()
                            } else if (drop.keys.indexOf("clothbound/book") >= 0) {
                                side.bookDroppedOnCollection(colRow.modelData.id, colRow.modelData.name)
                                drop.accept()
                            }
                        }
                    }
                }
            }
            ShelfRow {
                visible: !side.emptyLibrary || AppLibrary.collections.length > 0 || side.collapsed
                text: qsTr("New collection")
                glyph: Icons.plus
                muted: true
                onClicked: side.createCollection()
            }

            // Online section: always visible (even when library is empty) for catalogs & URLs.
            GroupLabel {
                text: qsTr("Online")
            }
            ShelfRow {
                text: qsTr("Browse catalogs")
                glyph: Icons.globe
                onClicked: side.catalogsRequested()
            }
            ShelfRow {
                text: qsTr("Add from URL")
                glyph: Icons.link
                onClicked: side.addUrlRequested()
            }
        }
    }

    Menu {
        id: collectionMenu
        property var target: null
        MenuItem {
            text: qsTr("Add books…")
            onTriggered: if (collectionMenu.target) side.addBooksToCollection(collectionMenu.target.id)
        }
        MenuItem {
            text: qsTr("Rename…")
            onTriggered: if (collectionMenu.target) side.renameCollection(collectionMenu.target.id, collectionMenu.target.name)
        }
        MenuItem {
            text: qsTr("Delete collection")
            onTriggered: side.deleteCollectionItem(collectionMenu.target)
        }
    }

    // --- Footer: transient Watching card (J2) & Intelligence status card --
    Column {
        id: footerCol
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 12
        x: 10
        width: side.width - 20
        spacing: 8
        clip: true

        // J2 transient watching card while books arrive.
        Rectangle {
            visible: !side.collapsed && AppLibrary.scanning && AppLibrary.folders.length > 0
            width: footerCol.width
            height: watchCol.implicitHeight + 20
            radius: Ui.radius(10, AppTheme.radius)
            color: Ui.tint(AppTheme.ink1, 0.04)
            border.width: 1
            border.color: Ui.tint(AppTheme.ink1, 0.06)

            Column {
                id: watchCol
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                anchors.leftMargin: 10
                anchors.rightMargin: 10
                spacing: 4

                Label {
                    width: parent.width
                    text: AppLibrary.folders.length > 0
                          ? qsTr("Watching %1").arg(side.shortFolder(AppLibrary.folders[0])) : ""
                    textFormat: Text.PlainText
                    color: AppTheme.ink1
                    font.pixelSize: 12
                    font.weight: Font.Medium
                    elide: Text.ElideMiddle
                }
                Label {
                    width: parent.width
                    text: qsTr("New books there are added by themselves.")
                    color: AppTheme.ink3
                    font.pixelSize: 11
                    wrapMode: Text.Wrap
                    lineHeight: 1.35
                }
            }
        }

        AbstractButton {
            id: footer
            visible: !(side.emptyLibrary && AppLibrary.scanning)
            width: footerCol.width
            height: side.collapsed ? 40 : 52
            hoverEnabled: true
            focusPolicy: Qt.TabFocus

            readonly property bool setUp: AppAi.hasKey || AppAi.hasLocal
            readonly property string where: !footer.setUp ? "none"
                                           : AppAi.preset === "local" ? "local"
                                           : AppAi.preset === "cloud" ? "cloud" : "hybrid"
            readonly property string title: qsTr("Settings")
            readonly property string detail: {
                if (!footer.setUp)
                    return qsTr("Reading, voices, AI")
                if (footer.where === "hybrid")
                    return qsTr("Hybrid · %1 + local").arg(AppAi.providerName)
                if (footer.where === "cloud") {
                    const spent = Number(AppAi.spentThisMonth).toLocaleCurrencyString(Qt.locale("en_US"), "$")
                    return AppAi.unlimitedBudget || AppAi.budget <= 0
                        ? qsTr("%1 · %2").arg(AppAi.providerName).arg(spent)
                        : qsTr("%1 · %2 / %3").arg(AppAi.providerName).arg(spent)
                              .arg(Number(AppAi.budget).toLocaleCurrencyString(Qt.locale("en_US"), "$"))
                }
                return AppAi.localTextModel !== ""
                    ? qsTr("Local · %1").arg(AppAi.localTextModel)
                    : qsTr("On this computer")
            }
            Accessible.role: Accessible.Button
            Accessible.name: footer.title + ", " + footer.detail

            background: Rectangle {
                radius: Ui.radius(10, AppTheme.radius)
                color: footer.pressed ? AppTheme.fillPressed
                     : footer.hovered ? AppTheme.fillHover
                     : side.collapsed ? "transparent" : Ui.tint(AppTheme.ink1, 0.04)
                border.width: footer.visualFocus ? 2 : (side.collapsed ? 0 : 1)
                border.color: footer.visualFocus ? AppTheme.accent : Ui.tint(AppTheme.ink1, 0.06)
            }
            contentItem: Item {
                Glyph {
                    id: settingsGlyph
                    anchors.left: parent.left
                    anchors.leftMargin: side.collapsed ? (footer.width - width) / 2 : 10
                    anchors.verticalCenter: parent.verticalCenter
                    width: 16
                    height: 16
                    stroke: 1.7
                    path: Icons.gear
                    color: footer.hovered ? AppTheme.ink1 : AppTheme.ink2
                }
                Column {
                    visible: !side.collapsed
                    anchors.left: settingsGlyph.right
                    anchors.leftMargin: 10
                    anchors.right: statusDot.visible ? statusDot.left : parent.right
                    anchors.rightMargin: 8
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 2
                    Label {
                        width: parent.width
                        text: footer.title
                        color: AppTheme.ink1
                        font.pixelSize: 12
                        font.weight: Font.Medium
                        elide: Text.ElideRight
                    }
                    Label {
                        width: parent.width
                        text: footer.detail
                        color: AppTheme.ink3
                        font.pixelSize: 11
                        elide: Text.ElideRight
                    }
                }
                Rectangle {
                    id: statusDot
                    visible: !side.collapsed && footer.setUp
                    anchors.right: parent.right
                    anchors.rightMargin: 10
                    anchors.verticalCenter: parent.verticalCenter
                    width: 7
                    height: 7
                    radius: 3.5
                    color: footer.where === "cloud" ? AppTheme.cloud : AppTheme.positive
                    Accessible.name: qsTr("Connected")
                }
            }
            onClicked: side.settingsRequested()
            ToolTip.visible: footer.hovered && (side.collapsed || (footer.setUp && AppAi.hasKey))
            ToolTip.text: {
                if (!footer.setUp)
                    return qsTr("Settings (Ctrl+,)") + " · " + footer.detail
                if (AppAi.hasKey && footer.where !== "local") {
                    const spent = Number(AppAi.spentThisMonth).toLocaleCurrencyString(Qt.locale("en_US"), "$")
                    const budgetStr = AppAi.unlimitedBudget || AppAi.budget <= 0
                        ? qsTr("%1 this month").arg(spent)
                        : qsTr("%1 of %2 this month").arg(spent)
                              .arg(Number(AppAi.budget).toLocaleCurrencyString(Qt.locale("en_US"), "$"))
                    return qsTr("Settings (Ctrl+,)") + " · " + AppAi.providerName + " · " + budgetStr
                }
                return qsTr("Settings (Ctrl+,)") + " · " + footer.detail
            }
            ToolTip.delay: 400
        }
    }
}
