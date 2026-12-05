pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ClothboundCore
import "../components"

import "../components/Icons.js" as Icons
import "../components/Ui.js" as Ui

// Settings, as a full view of its own: pages in a sidebar (General, Reading,
// Voices, Intelligence, Shortcuts, About) and the chosen one beside it.
// Ctrl+, opens it over the library or a book; Esc or Settings back returns.
FocusScope {
    id: settings

    property bool open: false
    // Internal page ids preserved ("listening" is labelled "Voices").
    property string page: "general"
    property var hostWindow: null
    property var toastHost: null
    property var readingSettings: null
    property var listenSettings: null
    property var libraryView: null

    signal closed()
    signal showWelcomeRequested(string mode)
    signal defaultSleepChanged()

    readonly property bool activeView: settings.open || settings.opacity > 0.01
    readonly property var pages: [
        { id: "general", label: qsTr("General"), glyph: Icons.gear, subtitle: "" },
        { id: "reading", label: qsTr("Reading"), glyph: Icons.bookOpen, subtitle: "" },
        { id: "listening", label: qsTr("Voices"), glyph: Icons.headphones, subtitle: "" },
        { id: "intelligence", label: qsTr("Intelligence"), glyph: Icons.sparkle,
          subtitle: qsTr("All of it is optional: Clothbound is a complete reader without a model. Each answer says where it was made.") },
        { id: "shortcuts", label: qsTr("Shortcuts"), glyph: Icons.keyboard, subtitle: "" },
        { id: "about", label: qsTr("About"), glyph: Icons.info, subtitle: "" }
    ]
    readonly property var currentPage: settings.pages.find(p => p.id === settings.page) || settings.pages[0]
    readonly property bool widePage: settings.page === "intelligence"

    function preparePage(which) {
        if (which === "intelligence" && intelligenceLoader.instance)
            intelligenceLoader.instance.prepare()
        else if (which === "listening" && listeningLoader.instance)
            listeningLoader.instance.prepare()
        else if (which === "about" && aboutLoader.instance)
            aboutLoader.instance.prepare()
    }
    function selectPage(which) {
        if (!settings.pages.some(p => p.id === which))
            return
        const same = (settings.page === which)
        settings.page = which
        if (same) {
            scroller.contentY = 0
            settings.preparePage(which)
        }
    }
    function show(which) {
        const previousPage = settings.page
        const wasOpen = settings.open
        if (which && settings.pages.some(p => p.id === which))
            settings.page = which
        else if (!settings.pages.some(p => p.id === settings.page))
            settings.page = "general"
        scroller.contentY = 0
        settings.open = true
        settings.forceActiveFocus()
        if (wasOpen && settings.page === previousPage)
            settings.preparePage(settings.page)
    }
    function close() {
        if (!settings.open)
            return
        if (intelligenceLoader.instance && intelligenceLoader.instance.budgetOpen) {
            intelligenceLoader.instance.closeBudget()
            return
        }
        if (settings.page === "intelligence" && intelligenceLoader.instance && intelligenceLoader.instance.replacing) {
            intelligenceLoader.instance.cancelReplace()
            return
        }
        if (settings.page === "shortcuts" && shortcutsLoader.instance && shortcutsLoader.instance.clearFilterIfActive())
            return
        settings.open = false
        settings.closed()
    }
    function step(delta) {
        const ids = settings.pages.map(p => p.id)
        const idx = Math.max(0, ids.indexOf(settings.page))
        settings.selectPage(ids[(idx + delta + ids.length) % ids.length])
    }

    visible: settings.opacity > 0
    opacity: settings.open ? 1 : 0
    Accessible.role: Accessible.Dialog
    Accessible.name: qsTr("Settings")
    Behavior on opacity { NumberAnimation { duration: AppTheme.reducedMotion ? 0 : 120 } }
    Keys.onEscapePressed: (event) => {
        settings.close()
        event.accepted = true
    }
    Keys.onUpPressed: (event) => {
        if (!(event.modifiers & Qt.ControlModifier))
            return
        settings.step(-1)
        event.accepted = true
    }
    Keys.onDownPressed: (event) => {
        if (!(event.modifiers & Qt.ControlModifier))
            return
        settings.step(1)
        event.accepted = true
    }

    Rectangle {
        anchors.fill: parent
        color: AppTheme.ground
        // Nothing underneath reacts while settings are open.
        MouseArea {
            anchors.fill: parent
            enabled: settings.open
            acceptedButtons: Qt.AllButtons
            onWheel: (wheel) => wheel.accepted = true
        }
    }

    // --- Sidebar (232 px) --------------------------------------------------
    Rectangle {
        id: side
        anchors.left: parent.left
        width: 232
        height: parent.height
        color: AppTheme.sidebar
        Rectangle { anchors.right: parent.right; width: 1; height: parent.height; color: AppTheme.hairline }

        AbstractButton {
            id: back
            anchors.left: parent.left
            anchors.leftMargin: 10
            anchors.right: parent.right
            anchors.rightMargin: 10
            y: 14
            height: 30
            hoverEnabled: true
            focusPolicy: Qt.TabFocus
            Accessible.role: Accessible.Button
            Accessible.name: qsTr("Back from Settings")
            onClicked: settings.close()
            HoverHandler { cursorShape: Qt.PointingHandCursor }
            background: Rectangle {
                radius: Ui.radius(7, AppTheme.radius)
                color: back.pressed ? AppTheme.fillPressed : back.hovered ? AppTheme.fill : "transparent"
                Rectangle {
                    anchors.fill: parent
                    anchors.margins: -3
                    visible: back.visualFocus
                    radius: Ui.radius(10, AppTheme.radius)
                    color: "transparent"
                    border.width: 2
                    border.color: AppTheme.accent
                }
            }
            contentItem: Item {
                Row {
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.left: parent.left
                    anchors.leftMargin: 8
                    spacing: 6
                    Glyph {
                        anchors.verticalCenter: parent.verticalCenter
                        width: 15
                        height: 15
                        stroke: 2
                        path: Icons.chevronLeft
                        color: back.hovered ? AppTheme.ink1 : AppTheme.ink3
                    }
                    Label {
                        anchors.verticalCenter: parent.verticalCenter
                        text: qsTr("Settings")
                        color: back.hovered ? AppTheme.ink1 : AppTheme.ink3
                        font.pixelSize: 13
                        font.weight: Font.Medium
                    }
                }
            }
            ToolTip.visible: back.hovered
            ToolTip.text: qsTr("Back (Esc)")
            ToolTip.delay: 600
        }

        Column {
            id: navList
            anchors.left: parent.left
            anchors.leftMargin: 10
            anchors.right: parent.right
            anchors.rightMargin: 10
            y: 54
            spacing: 2

            Repeater {
                id: navRepeater
                model: settings.pages
                delegate: AbstractButton {
                    id: entry
                    required property var modelData
                    required property int index
                    readonly property bool current: settings.page === entry.modelData.id
                    width: navList.width
                    height: 32
                    hoverEnabled: true
                    focusPolicy: Qt.TabFocus
                    Accessible.role: Accessible.PageTab
                    Accessible.name: String(entry.modelData.label || "")
                    Accessible.selected: entry.current
                    HoverHandler { cursorShape: Qt.PointingHandCursor }
                    onClicked: settings.selectPage(entry.modelData.id)
                    Keys.onUpPressed: (event) => {
                        const prev = (entry.index - 1 + settings.pages.length) % settings.pages.length
                        settings.selectPage(settings.pages[prev].id)
                        const item = navRepeater.itemAt(prev)
                        if (item)
                            item.forceActiveFocus()
                        event.accepted = true
                    }
                    Keys.onDownPressed: (event) => {
                        const next = (entry.index + 1) % settings.pages.length
                        settings.selectPage(settings.pages[next].id)
                        const item = navRepeater.itemAt(next)
                        if (item)
                            item.forceActiveFocus()
                        event.accepted = true
                    }
                    Keys.onPressed: (event) => {
                        if (event.key === Qt.Key_Home) {
                            settings.selectPage(settings.pages[0].id)
                            const first = navRepeater.itemAt(0)
                            if (first)
                                first.forceActiveFocus()
                            event.accepted = true
                        } else if (event.key === Qt.Key_End) {
                            const lastIdx = settings.pages.length - 1
                            settings.selectPage(settings.pages[lastIdx].id)
                            const last = navRepeater.itemAt(lastIdx)
                            if (last)
                                last.forceActiveFocus()
                            event.accepted = true
                        }
                    }
                    background: Rectangle {
                        radius: Ui.radius(7, AppTheme.radius)
                        color: entry.current ? AppTheme.accentSoft
                             : entry.pressed ? AppTheme.fillPressed
                             : entry.hovered ? AppTheme.fill : "transparent"
                        Rectangle {
                            visible: entry.current
                            anchors.left: parent.left
                            anchors.leftMargin: 2
                            anchors.verticalCenter: parent.verticalCenter
                            width: 3
                            height: 14
                            radius: 1
                            color: AppTheme.accent
                        }
                        Rectangle {
                            anchors.fill: parent
                            anchors.margins: -3
                            visible: entry.visualFocus
                            radius: Ui.radius(10, AppTheme.radius)
                            color: "transparent"
                            border.width: 2
                            border.color: AppTheme.accent
                        }
                    }
                    contentItem: Item {
                        Rectangle {
                            id: iconBadge
                            anchors.left: parent.left
                            anchors.leftMargin: 10
                            anchors.verticalCenter: parent.verticalCenter
                            width: 20
                            height: 20
                            radius: Ui.radius(5, AppTheme.radius)
                            color: entry.current ? AppTheme.accent : Ui.tint(AppTheme.ink1, 0.08)
                            Glyph {
                                anchors.centerIn: parent
                                width: 12
                                height: 12
                                stroke: 2.0
                                path: String(entry.modelData.glyph || "")
                                color: entry.current ? AppTheme.accentOn : AppTheme.ink2
                            }
                        }
                        Label {
                            anchors.left: iconBadge.right
                            anchors.leftMargin: 10
                            anchors.right: parent.right
                            anchors.rightMargin: 8
                            anchors.verticalCenter: parent.verticalCenter
                            text: String(entry.modelData.label || "")
                            color: entry.current ? AppTheme.ink1 : AppTheme.ink2
                            font.pixelSize: 13
                            font.weight: entry.current ? Font.Medium : Font.Normal
                            elide: Text.ElideRight
                        }
                    }
                }
            }
        }

        Row {
            anchors.left: parent.left
            anchors.leftMargin: 18
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 14
            spacing: 6
            opacity: 0.72
            KeyHint { text: "Esc"; keycap: true }
            Label {
                anchors.verticalCenter: parent.verticalCenter
                text: qsTr("Close")
                color: AppTheme.ink4
                font.pixelSize: 11
            }
        }
    }

    // --- The chosen page (only the active tab stays loaded) ----------------
    Flickable {
        id: scroller
        anchors.left: side.right
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        contentWidth: scroller.width
        contentHeight: pageColumn.implicitHeight + 68
        boundsBehavior: Flickable.StopAtBounds
        maximumFlickVelocity: 4500
        flickDeceleration: 2200
        pixelAligned: true
        clip: true
        ScrollBar.vertical: ScrollBar {}
        SmoothWheel { stepSize: 120 }

        Connections {
            target: settings
            function onPageChanged() { scroller.contentY = 0 }
        }

        ColumnLayout {
            id: pageColumn
            x: Math.max(32, Math.round((scroller.width - pageColumn.width) / 2))
            y: 28
            width: settings.widePage ? Math.min(1040, Math.max(320, scroller.width - 64))
                                     : Math.min(680, Math.max(320, scroller.width - 64))
            spacing: settings.widePage ? 22 : 16

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 4
                Label {
                    Layout.fillWidth: true
                    text: String(settings.currentPage.label || "")
                    color: AppTheme.ink1
                    font.pixelSize: AppTheme.scale.pageTitle
                    font.weight: Font.DemiBold
                }
                Label {
                    Layout.fillWidth: true
                    visible: String(settings.currentPage.subtitle || "") !== ""
                    text: String(settings.currentPage.subtitle || "")
                    color: AppTheme.ink3
                    font.pixelSize: 13
                    wrapMode: Text.Wrap
                    lineHeight: 1.4
                }
            }

            Loader {
                id: generalLoader
                active: settings.activeView && settings.page === "general"
                readonly property var instance: generalLoader.item
                visible: generalLoader.active
                Layout.fillWidth: true
                sourceComponent: SettingsGeneral {
                    toastHost: settings.toastHost
                    libraryView: settings.libraryView
                    onOpenPageRequested: (pageId) => settings.selectPage(pageId)
                }
            }
            Loader {
                id: readingLoader
                active: settings.activeView && settings.page === "reading"
                readonly property var instance: readingLoader.item
                visible: readingLoader.active
                Layout.fillWidth: true
                sourceComponent: SettingsReading {
                    toastHost: settings.toastHost
                    readingSettings: settings.readingSettings
                }
            }
            Loader {
                id: listeningLoader
                active: settings.activeView && settings.page === "listening"
                readonly property var instance: listeningLoader.item
                visible: listeningLoader.active
                Layout.fillWidth: true
                sourceComponent: SettingsListening {
                    toastHost: settings.toastHost
                    listenSettings: settings.listenSettings
                    onOpenPageRequested: (pageId) => settings.selectPage(pageId)
                    onDefaultSleepChanged: settings.defaultSleepChanged()
                }
                onLoaded: if (settings.open && listeningLoader.instance) listeningLoader.instance.prepare()
            }
            Loader {
                id: intelligenceLoader
                active: settings.activeView && settings.page === "intelligence"
                readonly property var instance: intelligenceLoader.item
                visible: intelligenceLoader.active
                Layout.fillWidth: true
                sourceComponent: SettingsIntelligence {
                    toastHost: settings.toastHost
                }
                onLoaded: if (settings.open && intelligenceLoader.instance) intelligenceLoader.instance.prepare()
            }
            Loader {
                id: shortcutsLoader
                active: settings.activeView && settings.page === "shortcuts"
                readonly property var instance: shortcutsLoader.item
                visible: shortcutsLoader.active
                Layout.fillWidth: true
                sourceComponent: SettingsShortcuts {}
            }
            Loader {
                id: aboutLoader
                active: settings.activeView && settings.page === "about"
                readonly property var instance: aboutLoader.item
                visible: aboutLoader.active
                Layout.fillWidth: true
                sourceComponent: SettingsAbout {
                    toastHost: settings.toastHost
                    onShowWelcomeRequested: (mode) => settings.showWelcomeRequested(mode)
                }
                onLoaded: if (settings.open && aboutLoader.instance) aboutLoader.instance.prepare()
            }
        }
    }
}
