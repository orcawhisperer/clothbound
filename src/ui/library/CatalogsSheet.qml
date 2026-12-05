pragma ComponentBehavior: Bound

import ClothboundCore
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../components"

import "../components/Icons.js" as Icons
import "../components/Ui.js" as Ui

// Spacious OPDS 1.2 & OPDS 2.0 catalog browser modal sheet:
// Left rail (220 px) with curated DRM-free public catalogs + user servers,
// right pane with breadcrumbs, search, inline HTTP 401 sign-in, and
// diffed ListModel entries (CatalogsEntryList) + add-server form (CatalogsAddServer).
FocusScope {
    id: sheet

    property bool open: false
    property int targetCollectionId: 0
    property bool addingServer: false
    property string confirmRemoveId: ""
    property bool showAuthPassword: false

    // Glyphs not shared in Icons.js.
    readonly property string serverIcon: "M4.5 5.5 H19.5 Q20.5 5.5 20.5 6.5 V9.5 Q20.5 10.5 19.5 10.5 H4.5 Q3.5 10.5 3.5 9.5 V6.5 Q3.5 5.5 4.5 5.5 Z M4.5 13.5 H19.5 Q20.5 13.5 20.5 14.5 V17.5 Q20.5 18.5 19.5 18.5 H4.5 Q3.5 18.5 3.5 17.5 V14.5 Q3.5 13.5 4.5 13.5 Z M7 8 H7.01 M7 16 H7.01"
    readonly property string lockIcon: "M6.5 11 H17.5 Q19 11 19 12.5 V18.5 Q19 20 17.5 20 H6.5 Q5 20 5 18.5 V12.5 Q5 11 6.5 11 Z M8.5 11 V8 A3.5 3.5 0 0 1 15.5 8 V11"
    readonly property string eyeIcon: "M2.5 12 C5 7.5 8.5 5.5 12 5.5 C15.5 5.5 19 7.5 21.5 12 C19 16.5 15.5 18.5 12 18.5 C8.5 18.5 5 16.5 2.5 12 Z M14.8 12 A2.8 2.8 0 1 1 9.2 12 A2.8 2.8 0 1 1 14.8 12 Z"
    readonly property string eyeOffIcon: "M3 3 L21 21 M10.5 5.7 A9.2 9.2 0 0 1 21.5 12 A11.8 11.8 0 0 1 18.2 16.2 M14.2 14.2 A2.8 2.8 0 0 1 9.8 9.8 M6.5 7.8 A11.5 11.5 0 0 0 2.5 12 C5 16.5 8.5 18.5 12 18.5 A9.3 9.3 0 0 0 15 18"
    readonly property string refreshIcon: "M19 12 A7 7 0 1 1 16.95 7.05 M19 4.5 V8.5 H15"

    readonly property var builtInCatalogs: (AppOpds.catalogs || []).filter(c => Boolean(c.builtIn))
    readonly property var customCatalogs: (AppOpds.catalogs || []).filter(c => !c.builtIn)

    signal openBook(int bookId)
    signal closed()

    function show() {
        sheet.addingServer = false
        sheet.confirmRemoveId = ""
        sheet.open = true
        sheet.forceActiveFocus()
        if (AppOpds.activeCatalogId === "" && AppOpds.catalogs && AppOpds.catalogs.length > 0)
            AppOpds.openCatalog(AppOpds.catalogs[0].id)
    }

    function close() {
        if (!sheet.open)
            return
        sheet.addingServer = false
        sheet.confirmRemoveId = ""
        sheet.open = false
        sheet.closed()
    }

    function openAddServer() {
        sheet.confirmRemoveId = ""
        sheet.addingServer = true
        addServerForm.reset()
    }

    function submitAuth() {
        if (AppOpds.activeCatalogId === "")
            return
        if (AppOpds.updateCatalogCredentials(AppOpds.activeCatalogId, authUserField.text.trim(), authPassField.text)) {
            authPassField.text = ""
            AppOpds.retry()
        }
    }

    function submitSearch() {
        const q = searchField.text.trim()
        if (q !== "")
            AppOpds.search(q)
    }

    function syncFeed() {
        const crumbs = AppOpds.breadcrumbs || []
        const topUrl = crumbs.length > 0 ? (crumbs[crumbs.length - 1].url || "") : ""
        const navKey = (AppOpds.activeCatalogId || "") + "|" + crumbs.length + "|" + topUrl + "|" + (AppOpds.feedTitle || "")
        entryList.syncEntries(AppOpds.entries || [], navKey)
    }

    Component.onCompleted: sheet.syncFeed()

    Connections {
        target: AppOpds
        function onFeedChanged() {
            if (AppOpds.authRequired) {
                authUserField.text = AppOpds.activeCatalogUsername || ""
                authPassField.text = ""
                sheet.showAuthPassword = false
                if (sheet.open && !sheet.addingServer) {
                    if (authUserField.text === "")
                        authUserField.forceActiveFocus()
                    else
                        authPassField.forceActiveFocus()
                }
            }
            sheet.syncFeed()
        }
    }

    anchors.fill: parent
    Accessible.role: Accessible.Dialog
    Accessible.name: qsTr("Browse OPDS catalogs")
    property real reveal: sheet.open ? 1 : 0
    Behavior on reveal {
        NumberAnimation {
            duration: AppTheme.reducedMotion ? 0 : (sheet.open ? 220 : 160)
            easing.type: sheet.open ? Easing.OutCubic : Easing.InCubic
        }
    }
    visible: sheet.reveal > 0.005
    opacity: sheet.reveal

    Keys.onShortcutOverride: (event) => {
        if (sheet.open && event.key === Qt.Key_Escape
                && (sheet.confirmRemoveId !== "" || sheet.addingServer || (searchField.activeFocus && searchField.text !== "")))
            event.accepted = true
    }
    Keys.onEscapePressed: (event) => {
        if (sheet.confirmRemoveId !== "") {
            sheet.confirmRemoveId = ""
            event.accepted = true
        } else if (sheet.addingServer) {
            sheet.addingServer = false
            sheet.forceActiveFocus()
            event.accepted = true
        } else if (searchField.activeFocus && searchField.text !== "") {
            searchField.text = ""
            event.accepted = true
        } else {
            sheet.close()
            event.accepted = true
        }
    }

    Rectangle {
        anchors.fill: parent
        color: AppTheme.scrim
        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.AllButtons
            onClicked: sheet.close()
            onWheel: (wheel) => wheel.accepted = true
        }
    }

    Rectangle {
        id: card
        anchors.centerIn: parent
        anchors.verticalCenterOffset: AppTheme.reducedMotion ? 0 : Math.round((1 - sheet.reveal) * 10)
        width: Math.max(520, Math.min(960, sheet.width - 64))
        height: Math.max(400, Math.min(680, sheet.height - 64))
        radius: Ui.radius(14, AppTheme.radius)
        color: AppTheme.ground
        border.width: 1
        border.color: Ui.tint(AppTheme.ink1, AppTheme.light ? 0.12 : 0.09)
        scale: AppTheme.reducedMotion ? 1.0 : (0.97 + 0.03 * sheet.reveal)

        MouseArea { anchors.fill: parent; acceptedButtons: Qt.AllButtons; onWheel: (wheel) => wheel.accepted = true }

        Rectangle {
            z: -1; anchors.fill: parent; anchors.topMargin: 16; anchors.margins: -6
            radius: card.radius > 0 ? card.radius + 6 : 0
            color: AppTheme.shadow; opacity: 0.52
        }

        Item {
            anchors.fill: parent
            anchors.margins: 1
            clip: true

            // --- Left catalog rail (220 px) --------------------------------
            Rectangle {
                id: rail
                anchors.left: parent.left; anchors.top: parent.top; anchors.bottom: parent.bottom
                width: 220; radius: Math.max(0, card.radius - 1); color: AppTheme.sidebar

                Rectangle { anchors.right: parent.right; anchors.top: parent.top; anchors.bottom: parent.bottom; width: Math.max(1, rail.radius); color: AppTheme.sidebar }
                Rectangle { anchors.right: parent.right; anchors.top: parent.top; anchors.bottom: parent.bottom; width: 1; color: AppTheme.hairline }

                Item {
                    id: railHeader
                    anchors.top: parent.top; anchors.left: parent.left; anchors.right: parent.right; height: 56
                    Row {
                        anchors.left: parent.left; anchors.leftMargin: 18; anchors.verticalCenter: parent.verticalCenter; spacing: 8
                        Glyph { anchors.verticalCenter: parent.verticalCenter; width: 16; height: 16; stroke: 1.7; path: Icons.globe; color: AppTheme.accentInk }
                        Label { anchors.verticalCenter: parent.verticalCenter; text: qsTr("Catalogs"); color: AppTheme.ink1; font.pixelSize: 15; font.weight: Font.DemiBold }
                    }
                }

                Flickable {
                    id: railFlick
                    anchors.top: railHeader.bottom; anchors.bottom: railFooter.top; anchors.left: parent.left; anchors.right: parent.right
                    contentWidth: width; contentHeight: railCol.implicitHeight + 16
                    boundsBehavior: Flickable.StopAtBounds; clip: true
                    ScrollBar.vertical: ScrollBar {}
                    SmoothWheel { stepSize: 90 }

                    Column {
                        id: railCol
                        width: railFlick.width; spacing: 2

                        Label {
                            x: 18; height: 24; verticalAlignment: Text.AlignBottom; bottomPadding: 4
                            text: qsTr("Public catalogs"); color: AppTheme.ink4; font.pixelSize: 11; font.weight: Font.DemiBold; font.letterSpacing: 0.22
                        }

                        Repeater {
                            model: sheet.builtInCatalogs
                            delegate: AbstractButton {
                                id: builtInRow
                                required property var modelData
                                readonly property bool selected: !sheet.addingServer && AppOpds.activeCatalogId === builtInRow.modelData.id
                                x: 10; width: railCol.width - 20; height: 48; hoverEnabled: true; focusPolicy: Qt.TabFocus
                                Accessible.role: Accessible.ListItem; Accessible.name: builtInRow.modelData.name; Accessible.selected: builtInRow.selected
                                HoverHandler { cursorShape: Qt.PointingHandCursor }
                                onClicked: { sheet.addingServer = false; sheet.confirmRemoveId = ""; searchField.text = ""; AppOpds.openCatalog(builtInRow.modelData.id) }
                                background: Rectangle {
                                    radius: Ui.radius(8, AppTheme.radius)
                                    color: builtInRow.selected ? AppTheme.accentSoft : builtInRow.pressed ? AppTheme.fillPressed : builtInRow.hovered ? AppTheme.fill : "transparent"
                                    border.width: builtInRow.visualFocus ? 2 : 0; border.color: AppTheme.accent
                                    Rectangle { visible: builtInRow.selected; anchors.left: parent.left; anchors.leftMargin: 2; anchors.verticalCenter: parent.verticalCenter; width: 3; height: 18; radius: 1.5; color: AppTheme.accent }
                                }
                                contentItem: Item {
                                    Glyph { id: catGlyph; anchors.left: parent.left; anchors.leftMargin: 10; anchors.verticalCenter: parent.verticalCenter; width: 15; height: 15; stroke: 1.7; path: builtInRow.modelData.authOptional ? sheet.lockIcon : Icons.globe; color: builtInRow.selected ? AppTheme.accentInk : AppTheme.ink3 }
                                    Column {
                                        anchors.left: catGlyph.right; anchors.leftMargin: 9; anchors.right: parent.right; anchors.rightMargin: 8; anchors.verticalCenter: parent.verticalCenter; spacing: 1
                                        Label { width: parent.width; text: builtInRow.modelData.name; textFormat: Text.PlainText; color: builtInRow.selected ? AppTheme.ink1 : AppTheme.ink2; font.pixelSize: 13; font.weight: builtInRow.selected ? Font.Medium : Font.Normal; elide: Text.ElideRight }
                                        Label { width: parent.width; text: builtInRow.modelData.subtitle || ""; textFormat: Text.PlainText; color: builtInRow.selected ? AppTheme.ink3 : AppTheme.ink4; font.pixelSize: 11; elide: Text.ElideRight }
                                    }
                                }
                            }
                        }

                        Label {
                            x: 18; height: 36; verticalAlignment: Text.AlignBottom; bottomPadding: 4
                            text: qsTr("Your servers"); color: AppTheme.ink4; font.pixelSize: 11; font.weight: Font.DemiBold; font.letterSpacing: 0.22
                        }

                        Label {
                            visible: sheet.customCatalogs.length === 0; x: 18; width: railCol.width - 36
                            text: qsTr("Calibre-Web, Kavita, Komga, Ubooquity…"); color: AppTheme.ink4; font.pixelSize: 11; wrapMode: Text.Wrap; lineHeight: 1.35
                        }

                        Repeater {
                            model: sheet.customCatalogs
                            delegate: Column {
                                id: customWrap
                                required property var modelData
                                readonly property bool confirming: sheet.confirmRemoveId === customWrap.modelData.id
                                readonly property bool selected: !sheet.addingServer && AppOpds.activeCatalogId === customWrap.modelData.id
                                width: railCol.width; spacing: 4

                                AbstractButton {
                                    id: customRow
                                    x: 10; width: railCol.width - 20; height: 46; hoverEnabled: true; focusPolicy: Qt.TabFocus
                                    Accessible.role: Accessible.ListItem; Accessible.name: customWrap.modelData.name; Accessible.selected: customWrap.selected
                                    HoverHandler { cursorShape: Qt.PointingHandCursor }
                                    onClicked: { sheet.addingServer = false; sheet.confirmRemoveId = ""; searchField.text = ""; AppOpds.openCatalog(customWrap.modelData.id) }
                                    Keys.onPressed: (event) => {
                                        if (event.key === Qt.Key_Delete || event.key === Qt.Key_Backspace) {
                                            sheet.confirmRemoveId = customWrap.confirming ? "" : customWrap.modelData.id
                                            event.accepted = true
                                            if (sheet.confirmRemoveId === customWrap.modelData.id)
                                                Qt.callLater(() => confirmRemoveBtn.forceActiveFocus())
                                        }
                                    }
                                    background: Rectangle {
                                        radius: Ui.radius(8, AppTheme.radius)
                                        color: customWrap.selected ? AppTheme.accentSoft : customRow.pressed ? AppTheme.fillPressed : customRow.hovered ? AppTheme.fill : "transparent"
                                        border.width: customRow.visualFocus ? 2 : 0; border.color: AppTheme.accent
                                        Rectangle { visible: customWrap.selected; anchors.left: parent.left; anchors.leftMargin: 2; anchors.verticalCenter: parent.verticalCenter; width: 3; height: 18; radius: 1.5; color: AppTheme.accent }
                                    }
                                    contentItem: Item {
                                        Glyph { id: srvGlyph; anchors.left: parent.left; anchors.leftMargin: 10; anchors.verticalCenter: parent.verticalCenter; width: 15; height: 15; stroke: 1.7; path: sheet.serverIcon; color: customWrap.selected ? AppTheme.accentInk : AppTheme.ink3 }
                                        Column {
                                            anchors.left: srvGlyph.right; anchors.leftMargin: 9; anchors.right: removeBtn.visible ? removeBtn.left : parent.right; anchors.rightMargin: 6; anchors.verticalCenter: parent.verticalCenter; spacing: 1
                                            Label { width: parent.width; text: customWrap.modelData.name; textFormat: Text.PlainText; color: customWrap.selected ? AppTheme.ink1 : AppTheme.ink2; font.pixelSize: 13; font.weight: customWrap.selected ? Font.Medium : Font.Normal; elide: Text.ElideRight }
                                            Label { width: parent.width; text: customWrap.modelData.subtitle || ""; textFormat: Text.PlainText; color: customWrap.selected ? AppTheme.ink3 : AppTheme.ink4; font.pixelSize: 11; elide: Text.ElideRight }
                                        }
                                        IconButton {
                                            id: removeBtn
                                            visible: customRow.hovered || customRow.activeFocus || removeBtn.activeFocus || customWrap.confirming
                                            anchors.right: parent.right; anchors.rightMargin: 4; anchors.verticalCenter: parent.verticalCenter
                                            width: 24; height: 24; tabFocusable: true; glyph: Icons.trash; tone: AppTheme.ink3
                                            tip: qsTr("Remove server (Del)"); Accessible.name: qsTr("Remove %1").arg(customWrap.modelData.name)
                                            onClicked: {
                                                sheet.confirmRemoveId = customWrap.confirming ? "" : customWrap.modelData.id
                                                if (sheet.confirmRemoveId === customWrap.modelData.id)
                                                    Qt.callLater(() => confirmRemoveBtn.forceActiveFocus())
                                            }
                                        }
                                    }
                                }

                                Rectangle {
                                    visible: customWrap.confirming; x: 10; width: railCol.width - 20; height: 36; radius: Ui.radius(7, AppTheme.radius)
                                    color: Ui.tint(AppTheme.danger, 0.10); border.width: 1; border.color: Ui.tint(AppTheme.danger, 0.28)
                                    RowLayout {
                                        anchors.fill: parent; anchors.leftMargin: 10; anchors.rightMargin: 6; spacing: 6
                                        Label { Layout.fillWidth: true; text: qsTr("Remove?"); color: AppTheme.ink1; font.pixelSize: 12; font.weight: Font.Medium }
                                        TextButton { id: cancelRemoveBtn; ghost: true; size: "compact"; text: qsTr("Cancel"); onClicked: { sheet.confirmRemoveId = ""; customRow.forceActiveFocus() } }
                                        TextButton {
                                            id: confirmRemoveBtn; size: "compact"; text: qsTr("Remove")
                                            onClicked: {
                                                const id = customWrap.modelData.id
                                                sheet.confirmRemoveId = ""
                                                AppOpds.removeCatalog(id)
                                                if (AppOpds.activeCatalogId === "" && AppOpds.catalogs && AppOpds.catalogs.length > 0)
                                                    AppOpds.openCatalog(AppOpds.catalogs[0].id)
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }

                Column {
                    id: railFooter
                    anchors.left: parent.left; anchors.right: parent.right; anchors.bottom: parent.bottom; padding: 10; spacing: 6
                    Rectangle { width: rail.width - 20; height: 1; color: AppTheme.hairline }
                    AbstractButton {
                        id: addServerBtn
                        width: rail.width - 20; height: 34; hoverEnabled: true; focusPolicy: Qt.TabFocus
                        Accessible.role: Accessible.Button; Accessible.name: qsTr("Add OPDS server")
                        HoverHandler { cursorShape: Qt.PointingHandCursor }
                        onClicked: sheet.addingServer ? (sheet.addingServer = false) : sheet.openAddServer()
                        background: Rectangle {
                            radius: Ui.radius(8, AppTheme.radius)
                            color: sheet.addingServer ? AppTheme.accentSoft : addServerBtn.pressed ? AppTheme.fillPressed : addServerBtn.hovered ? AppTheme.fillHover : Ui.tint(AppTheme.ink1, 0.04)
                            border.width: addServerBtn.visualFocus ? 2 : 1; border.color: addServerBtn.visualFocus || sheet.addingServer ? AppTheme.accent : Ui.tint(AppTheme.ink1, 0.08)
                        }
                        contentItem: Item {
                            Row {
                                anchors.centerIn: parent; spacing: 6
                                Glyph { anchors.verticalCenter: parent.verticalCenter; width: 13; height: 13; stroke: 2.1; path: Icons.plus; color: sheet.addingServer ? AppTheme.accentInk : AppTheme.ink2 }
                                Label { anchors.verticalCenter: parent.verticalCenter; text: qsTr("Add OPDS server"); color: sheet.addingServer ? AppTheme.ink1 : AppTheme.ink2; font.pixelSize: 12; font.weight: Font.Medium }
                            }
                        }
                    }
                    TextButton {
                        visible: AppOpds.hasHiddenBuiltIns; width: rail.width - 20; ghost: true; size: "compact"
                        text: qsTr("Restore public catalogs"); onClicked: AppOpds.restoreBuiltInCatalogs()
                    }
                }
            }

            // --- Right browser pane ----------------------------------------
            Item {
                id: browserPane
                anchors.left: rail.right; anchors.right: parent.right; anchors.top: parent.top; anchors.bottom: parent.bottom

                Item {
                    id: topBar
                    anchors.top: parent.top; anchors.left: parent.left; anchors.right: parent.right; height: 56

                    RowLayout {
                        anchors.fill: parent; anchors.leftMargin: 14; anchors.rightMargin: 12; spacing: 8

                        IconButton { visible: !sheet.addingServer; enabled: AppOpds.canGoBack; glyph: Icons.back; tone: AppTheme.ink2; tip: qsTr("Back"); onClicked: AppOpds.goBack() }

                        ColumnLayout {
                            Layout.fillWidth: true; spacing: 1
                            Row {
                                visible: !sheet.addingServer && AppOpds.breadcrumbs && AppOpds.breadcrumbs.length > 1
                                Layout.fillWidth: true; spacing: 4; clip: true
                                Repeater {
                                    model: AppOpds.breadcrumbs ? AppOpds.breadcrumbs.slice(0, Math.max(0, AppOpds.breadcrumbs.length - 1)) : []
                                    delegate: Row {
                                        id: crumbWrap; required property var modelData; required property int index; spacing: 4
                                        AbstractButton {
                                            id: crumbBtn; implicitHeight: 16; implicitWidth: Math.min(130, crumbLbl.implicitWidth); hoverEnabled: true
                                            Accessible.role: Accessible.Button; Accessible.name: crumbWrap.modelData.title || ""
                                            HoverHandler { cursorShape: Qt.PointingHandCursor }
                                            onClicked: AppOpds.navigateBreadcrumb(crumbWrap.index)
                                            contentItem: Label { id: crumbLbl; text: crumbWrap.modelData.title || ""; textFormat: Text.PlainText; color: crumbBtn.hovered ? AppTheme.ink1 : AppTheme.ink3; font.pixelSize: 11; elide: Text.ElideRight }
                                        }
                                        Glyph { anchors.verticalCenter: parent.verticalCenter; width: 10; height: 10; stroke: 2; path: Icons.chevronRight; color: AppTheme.ink4 }
                                    }
                                }
                            }
                            Label {
                                Layout.fillWidth: true
                                text: sheet.addingServer ? qsTr("Add OPDS server") : (AppOpds.feedTitle || AppOpds.activeCatalogName || qsTr("Browse catalogs"))
                                textFormat: Text.PlainText; color: AppTheme.ink1; font.pixelSize: 15; font.weight: Font.DemiBold; elide: Text.ElideRight
                            }
                        }

                        Rectangle {
                            visible: !sheet.addingServer && AppOpds.canSearch
                            Layout.preferredWidth: 210; Layout.preferredHeight: 30; radius: Ui.radius(7, AppTheme.radius)
                            color: Ui.tint(AppTheme.ink1, searchField.activeFocus ? 0.09 : 0.06)
                            border.width: searchField.activeFocus ? 1.5 : 0; border.color: AppTheme.accent
                            Glyph { id: searchGlyph; anchors.left: parent.left; anchors.leftMargin: 9; anchors.verticalCenter: parent.verticalCenter; width: 13; height: 13; stroke: 2; path: Icons.search; color: AppTheme.ink4 }
                            TextInput {
                                id: searchField
                                anchors.left: searchGlyph.right; anchors.leftMargin: 7; anchors.right: clearSearchBtn.visible ? clearSearchBtn.left : parent.right; anchors.rightMargin: 6; anchors.verticalCenter: parent.verticalCenter
                                color: AppTheme.ink1; selectionColor: Ui.tint(AppTheme.accent, 0.35); selectedTextColor: AppTheme.ink1
                                font.pixelSize: 12; clip: true; selectByMouse: true
                                Accessible.role: Accessible.EditableText; Accessible.name: qsTr("Search catalog")
                                Keys.onReturnPressed: sheet.submitSearch(); Keys.onEnterPressed: sheet.submitSearch()
                                Text { anchors.fill: parent; verticalAlignment: Text.AlignVCenter; visible: searchField.text === ""; text: qsTr("Search catalog…"); color: AppTheme.ink4; font: searchField.font; elide: Text.ElideRight }
                            }
                            IconButton { id: clearSearchBtn; visible: searchField.text !== ""; anchors.right: parent.right; anchors.rightMargin: 2; anchors.verticalCenter: parent.verticalCenter; width: 22; height: 22; tabFocusable: false; glyph: Icons.close; tone: AppTheme.ink3; tip: qsTr("Clear"); onClicked: searchField.text = "" }
                        }

                        IconButton { Layout.preferredWidth: 28; Layout.preferredHeight: 28; glyph: Icons.close; tone: AppTheme.ink3; tip: qsTr("Close (Esc)"); onClicked: sheet.close() }
                    }

                    Rectangle { anchors.bottom: parent.bottom; anchors.left: parent.left; anchors.right: parent.right; height: 1; color: AppTheme.hairline }
                }

                Item {
                    anchors.top: topBar.bottom; anchors.left: parent.left; anchors.right: parent.right; anchors.bottom: parent.bottom

                    // State 1: Inline Add OPDS Server Form
                    CatalogsAddServer {
                        id: addServerForm
                        visible: sheet.addingServer
                        anchors.fill: parent
                        onAdded: (catalogId) => { sheet.addingServer = false; searchField.text = ""; AppOpds.openCatalog(catalogId) }
                        onCancelled: sheet.addingServer = false
                    }

                    // State 2: Calm loading skeleton
                    Column {
                        visible: !sheet.addingServer && AppOpds.loading
                        anchors.fill: parent; anchors.margins: 20; spacing: 16
                        Repeater {
                            model: 5
                            delegate: RowLayout {
                                id: skelRow; required property int index
                                width: parent.width; spacing: 14
                                Skeleton { Layout.preferredWidth: 52; Layout.preferredHeight: 76; shimmer: !AppTheme.reducedMotion }
                                ColumnLayout {
                                    Layout.fillWidth: true; spacing: 8
                                    Skeleton { Layout.preferredWidth: Math.min(280, skelRow.width * 0.65); Layout.preferredHeight: 15; shimmer: !AppTheme.reducedMotion }
                                    Skeleton { Layout.preferredWidth: Math.min(180, skelRow.width * 0.4); Layout.preferredHeight: 11; shimmer: !AppTheme.reducedMotion }
                                    Skeleton { Layout.fillWidth: true; Layout.preferredHeight: 11; shimmer: !AppTheme.reducedMotion }
                                }
                                Skeleton { Layout.preferredWidth: 74; Layout.preferredHeight: 30; shimmer: !AppTheme.reducedMotion }
                            }
                        }
                    }

                    // State 3: Inline HTTP 401 Sign-In Card
                    Item {
                        visible: !sheet.addingServer && !AppOpds.loading && AppOpds.authRequired
                        anchors.fill: parent
                        Rectangle {
                            anchors.centerIn: parent; width: Math.min(410, parent.width - 48); height: authCol.implicitHeight + 44
                            radius: Ui.radius(12, AppTheme.radius); color: AppTheme.overlay; border.width: 1; border.color: AppTheme.hairline
                            ColumnLayout {
                                id: authCol; anchors.fill: parent; anchors.margins: 22; spacing: 12
                                RowLayout {
                                    spacing: 10
                                    Rectangle {
                                        Layout.preferredWidth: 32; Layout.preferredHeight: 32; radius: Ui.radius(8, AppTheme.radius); color: AppTheme.accentSoft
                                        Glyph { anchors.centerIn: parent; width: 16; height: 16; stroke: 1.8; path: sheet.lockIcon; color: AppTheme.accentInk }
                                    }
                                    ColumnLayout {
                                        Layout.fillWidth: true; spacing: 1
                                        Label { Layout.fillWidth: true; text: qsTr("Sign in to %1").arg(AppOpds.activeCatalogName || qsTr("catalog")); textFormat: Text.PlainText; color: AppTheme.ink1; font.pixelSize: 15; font.weight: Font.DemiBold; elide: Text.ElideRight }
                                        Label { Layout.fillWidth: true; text: qsTr("Authentication required"); color: AppTheme.ink3; font.pixelSize: 12 }
                                    }
                                }
                                Label { visible: AppOpds.authHint !== ""; Layout.fillWidth: true; text: AppOpds.authHint; textFormat: Text.PlainText; color: AppTheme.ink2; font.pixelSize: 12; wrapMode: Text.Wrap; lineHeight: 1.4 }
                                Label { text: qsTr("Username or email"); color: AppTheme.ink2; font.pixelSize: 12; font.weight: Font.Medium }
                                TextField {
                                    id: authUserField; Layout.fillWidth: true; placeholderText: qsTr("Username or Patron email")
                                    Accessible.role: Accessible.EditableText; Accessible.name: qsTr("Catalog username or email")
                                    Keys.onReturnPressed: sheet.submitAuth(); Keys.onEnterPressed: sheet.submitAuth()
                                }
                                Label { text: qsTr("Password"); color: AppTheme.ink2; font.pixelSize: 12; font.weight: Font.Medium }
                                RowLayout {
                                    Layout.fillWidth: true; spacing: 4
                                    TextField {
                                        id: authPassField; Layout.fillWidth: true; placeholderText: qsTr("Optional for email-only catalogs")
                                        echoMode: sheet.showAuthPassword ? TextInput.Normal : TextInput.Password
                                        Accessible.role: Accessible.EditableText; Accessible.name: qsTr("Catalog password")
                                        Keys.onReturnPressed: sheet.submitAuth(); Keys.onEnterPressed: sheet.submitAuth()
                                    }
                                    IconButton {
                                        Layout.preferredWidth: 30; Layout.preferredHeight: 30
                                        glyph: sheet.showAuthPassword ? sheet.eyeOffIcon : sheet.eyeIcon; tone: AppTheme.ink3
                                        tip: sheet.showAuthPassword ? qsTr("Hide password") : qsTr("Show password")
                                        onClicked: sheet.showAuthPassword = !sheet.showAuthPassword
                                    }
                                }
                                RowLayout {
                                    Layout.fillWidth: true; spacing: 6
                                    Glyph { Layout.preferredWidth: 13; Layout.preferredHeight: 13; stroke: 1.8; path: Icons.shieldCheck; color: AppTheme.positiveInk }
                                    Label { Layout.fillWidth: true; text: qsTr("Password is stored in your desktop keyring"); color: AppTheme.ink3; font.pixelSize: 11; wrapMode: Text.Wrap }
                                }
                                RowLayout {
                                    Layout.fillWidth: true; Layout.topMargin: 4
                                    Item { Layout.fillWidth: true }
                                    TextButton { primary: true; text: qsTr("Sign in"); enabled: authUserField.text.trim() !== "" || authPassField.text !== ""; onClicked: sheet.submitAuth() }
                                }
                            }
                        }
                    }

                    // State 4: Calm Error Retry
                    Item {
                        visible: !sheet.addingServer && !AppOpds.loading && !AppOpds.authRequired && AppOpds.error !== ""
                        anchors.fill: parent
                        ColumnLayout {
                            anchors.centerIn: parent; width: Math.min(380, parent.width - 48); spacing: 12
                            Glyph { Layout.alignment: Qt.AlignHCenter; Layout.preferredWidth: 28; Layout.preferredHeight: 28; stroke: 1.6; path: Icons.infoCircle; color: AppTheme.ink3 }
                            Label { Layout.fillWidth: true; horizontalAlignment: Text.AlignHCenter; text: qsTr("Couldn't load catalog"); color: AppTheme.ink1; font.pixelSize: 15; font.weight: Font.DemiBold }
                            Label { Layout.fillWidth: true; horizontalAlignment: Text.AlignHCenter; text: AppOpds.error; textFormat: Text.PlainText; color: AppTheme.ink3; font.pixelSize: 13; wrapMode: Text.Wrap; lineHeight: 1.4 }
                            RowLayout {
                                Layout.alignment: Qt.AlignHCenter; Layout.topMargin: 4; spacing: 8
                                TextButton { visible: AppOpds.canGoBack; ghost: true; text: qsTr("Go back"); onClicked: AppOpds.goBack() }
                                TextButton { primary: true; glyph: sheet.refreshIcon; text: qsTr("Try again"); onClicked: AppOpds.retry() }
                            }
                        }
                    }

                    // State 5: Empty feed
                    Item {
                        visible: !sheet.addingServer && !AppOpds.loading && !AppOpds.authRequired && AppOpds.error === "" && entryList.entryCount === 0
                        anchors.fill: parent
                        ColumnLayout {
                            anchors.centerIn: parent; width: Math.min(340, parent.width - 48); spacing: 10
                            Label { Layout.fillWidth: true; horizontalAlignment: Text.AlignHCenter; text: qsTr("No books found here"); color: AppTheme.ink2; font.pixelSize: 14; font.weight: Font.Medium }
                            Label { Layout.fillWidth: true; horizontalAlignment: Text.AlignHCenter; text: qsTr("Choose another section or try a different search."); color: AppTheme.ink3; font.pixelSize: 12; wrapMode: Text.Wrap }
                            TextButton { visible: AppOpds.canGoBack; Layout.alignment: Qt.AlignHCenter; Layout.topMargin: 4; text: qsTr("Go back"); onClicked: AppOpds.goBack() }
                        }
                    }

                    // State 6: Diffed ListModel Entries List
                    CatalogsEntryList {
                        id: entryList
                        visible: !sheet.addingServer && !AppOpds.loading && !AppOpds.authRequired && AppOpds.error === "" && entryList.entryCount > 0
                        anchors.fill: parent
                        targetCollectionId: sheet.targetCollectionId
                        onOpenBook: (bookId) => { sheet.openBook(bookId); sheet.close() }
                    }
                }
            }
        }
    }
}
