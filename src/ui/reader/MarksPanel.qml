pragma ComponentBehavior: Bound

import QtCore
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ClothboundCore
import "../components"

import "../components/Icons.js" as Icons
import "../components/Ui.js" as Ui
import "../components/Themes.js" as Themes

// Everything marked in the book: highlights, notes, and bookmarks, in the
// book's order, by chapter. One goes to its place; all of them can be
// exported (Obsidian Markdown, Clean Markdown, Readwise CSV, or Obsidian vault)
// or copied as Markdown.
SidePanel {
    id: panel

    persistKey: "marksWidth"
    title: qsTr("Highlights & notes")
    glyph: Icons.bookmark

    Accessible.role: Accessible.Pane
    Accessible.name: qsTr("Highlights and notes")

    property string filter: "all"
    property int revision: 0
    property var toastHost: null
    readonly property var filteredMarks: revision >= 0 ? AppMarks.filtered(filter) : []
    readonly property var swatches: Themes.swatches
    readonly property bool vaultConfigured: String(notesSettings.vaultFolder || "").trim() !== ""

    readonly property color menuBg: panel.look ? panel.look.popover : AppTheme.overlay
    readonly property color menuFg: panel.look ? panel.look.fg : AppTheme.ink1
    readonly property color menuMuted: panel.look ? panel.look.muted : AppTheme.ink3
    readonly property color menuLine: panel.look ? panel.look.line : AppTheme.separator
    readonly property color menuAccent: panel.look ? panel.look.link : AppTheme.accentInk
    readonly property color menuAccentFg: Ui.readableOn(menuAccent)
    readonly property color menuShadow: (panel.look && panel.look.dark) ? "#73000000" : "#26000000"

    signal chosen(int chapter, var offset)
    signal toastMessage(string message, string actionText, var actionCallback)

    Settings {
        id: notesSettings
        location: AppRuntime.settingsUrl
        category: "notes"
        property string vaultFolder: ""
    }

    function notify(message, actionText, actionCallback) {
        if (panel.toastHost && typeof panel.toastHost.show === "function") {
            if (actionText && actionText !== "")
                panel.toastHost.show(message, actionText, actionCallback)
            else
                panel.toastHost.show(message)
        } else {
            panel.toastMessage(message, actionText || "", actionCallback || null)
        }
    }

    function safeTitle() {
        const raw = String(AppReader.title || "").trim()
        const cleaned = raw.replace(/[\\/:*?"<>|\x00-\x1f]+/g, "-").replace(/\s+/g, " ").slice(0, 120).trim()
        return cleaned !== "" ? cleaned : "clothbound-notes"
    }

    function bookSourceUrl() {
        if (AppReader.bookId <= 0)
            return ""
        const info = AppLibrary.book(AppReader.bookId)
        return info && info.sourceUrl ? String(info.sourceUrl) : ""
    }

    function finishExport(path, format) {
        const saved = AppMarks.exportToFile(path, AppReader.title, AppReader.author, format, panel.bookSourceUrl())
        if (saved !== "")
            panel.notify(qsTr("Saved notes to %1").arg(saved), "", null)
        else
            panel.notify(qsTr("Could not save notes"), "", null)
    }

    function saveToObsidianVault() {
        let dir = String(notesSettings.vaultFolder || "").trim()
        if (dir === "")
            return
        if (dir.startsWith("file://"))
            dir = decodeURIComponent(dir.slice(7))
        dir = dir.replace(/\/+$/, "")
        const targetPath = dir + "/" + panel.safeTitle() + ".md"
        panel.finishExport(targetPath, "obsidian")
    }

    Connections {
        target: AppMarks
        function onChanged() { panel.revision++ }
    }

    Connections {
        target: AppPicker
        function onSaveFileChosen(url, tag) {
            if (tag === "marks-obsidian")
                panel.finishExport(url.toString(), "obsidian")
            else if (tag === "marks-standard")
                panel.finishExport(url.toString(), "standard")
            else if (tag === "marks-readwise")
                panel.finishExport(url.toString(), "readwise-csv")
        }
    }

    function show() {
        panel.open = true
        list.currentIndex = panel.filteredMarks.length > 0 ? 0 : -1
        list.forceActiveFocus()
    }
    function activate(idx) {
        if (idx < 0 || idx >= panel.filteredMarks.length)
            return
        const item = panel.filteredMarks[idx]
        panel.chosen(item.chapter, item.start)
        panel.close()
    }
    function removeMark(item) {
        if (!item)
            return
        const isBookmark = item.kind === "bookmark"
        AppMarks.remove(item.markId)
        panel.notify(isBookmark ? qsTr("Bookmark removed") : qsTr("Highlight removed"),
                     qsTr("Undo"), () => AppMarks.undo())
    }

    Menu {
        id: exportMenu
        topPadding: 6
        bottomPadding: 6
        palette.window: panel.menuBg
        palette.windowText: panel.menuFg
        palette.text: panel.menuFg
        palette.buttonText: panel.menuFg
        palette.mid: panel.menuMuted
        palette.light: panel.menuBg
        palette.dark: panel.menuLine
        palette.highlight: panel.menuAccent
        palette.highlightedText: panel.menuAccentFg
        palette.link: panel.menuAccent
        palette.shadow: panel.menuShadow
        background: Rectangle {
            implicitWidth: 264
            radius: Ui.radius(10, AppTheme.radius)
            color: panel.menuBg
            border.color: panel.menuLine
            Rectangle {
                z: -1
                anchors.fill: parent
                anchors.topMargin: 4
                anchors.bottomMargin: -4
                radius: parent.radius
                color: "black"
                opacity: (panel.look && panel.look.dark) ? 0.35 : 0.12
            }
        }
        MenuItem {
            text: qsTr("Save Obsidian Markdown (.md)…")
            Accessible.role: Accessible.MenuItem
            Accessible.name: text
            onTriggered: AppPicker.chooseSaveFile(qsTr("Save Obsidian Markdown"),
                                                  panel.safeTitle() + ".md",
                                                  qsTr("Markdown"), ["*.md"], "marks-obsidian")
        }
        MenuItem {
            text: qsTr("Save Clean Markdown (.md)…")
            Accessible.role: Accessible.MenuItem
            Accessible.name: text
            onTriggered: AppPicker.chooseSaveFile(qsTr("Save Clean Markdown"),
                                                  panel.safeTitle() + ".md",
                                                  qsTr("Markdown"), ["*.md"], "marks-standard")
        }
        MenuItem {
            text: qsTr("Save Readwise CSV (.csv)…")
            Accessible.role: Accessible.MenuItem
            Accessible.name: text
            onTriggered: AppPicker.chooseSaveFile(qsTr("Save Readwise CSV"),
                                                  panel.safeTitle() + ".csv",
                                                  qsTr("CSV files"), ["*.csv"], "marks-readwise")
        }
        MenuSeparator {
            visible: panel.vaultConfigured
            height: visible ? implicitHeight : 0
        }
        MenuItem {
            visible: panel.vaultConfigured
            height: visible ? implicitHeight : 0
            text: qsTr("Save to Obsidian vault")
            Accessible.role: Accessible.MenuItem
            Accessible.name: text
            onTriggered: panel.saveToObsidianVault()
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.topMargin: 12
        anchors.bottomMargin: 12
        spacing: 10

        Segmented {
            id: filterTabs
            objectName: "marksFilterTabs"
            Layout.fillWidth: true
            Layout.leftMargin: 16
            Layout.rightMargin: 16
            compact: true
            Accessible.role: Accessible.PageTabList
            Accessible.name: qsTr("Filter highlights and notes")
            model: [{ value: "all", label: qsTr("All") },
                    { value: "highlights", label: qsTr("Highlights") },
                    { value: "notes", label: qsTr("Notes") },
                    { value: "bookmarks", label: qsTr("Bookmarks") }]
            current: panel.filter
            onActivated: (value) => { panel.filter = value }
        }

        // Fill the remaining height whenever the list is empty so the tab bar
        // stays pinned to the top and the footer stays pinned to the bottom.
        Item {
            id: emptyState
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: AppMarks.count === 0 || panel.filteredMarks.length === 0

            Label {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.leftMargin: 18
                anchors.rightMargin: 18
                anchors.topMargin: 18
                text: AppMarks.count === 0
                    ? qsTr("Select words on the page to highlight them or add a note. B bookmarks the page.")
                    : panel.filter === "highlights" ? qsTr("No highlights yet.")
                    : panel.filter === "notes" ? qsTr("No notes yet.")
                    : panel.filter === "bookmarks" ? qsTr("No bookmarks yet.")
                    : qsTr("No marks yet.")
                color: panel.look ? panel.look.muted : panel.palette.mid
                font.pixelSize: 13
                wrapMode: Text.Wrap
            }
        }

        ListView {
            id: list
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: panel.filteredMarks.length > 0
            clip: true
            focus: true
            keyNavigationEnabled: true
            keyNavigationWraps: false
            currentIndex: count > 0 ? 0 : -1
            model: panel.filteredMarks
            boundsBehavior: Flickable.StopAtBounds
            maximumFlickVelocity: 4500
            flickDeceleration: 2200
            pixelAligned: true
            ScrollBar.vertical: ScrollBar {}
            SmoothWheel { stepSize: 110 }

            Accessible.role: Accessible.List
            Accessible.name: qsTr("Book marks")

            onCountChanged: {
                if (count === 0)
                    currentIndex = -1
                else if (currentIndex < 0 || currentIndex >= count)
                    currentIndex = Math.min(Math.max(0, currentIndex), count - 1)
            }

            Keys.onReturnPressed: panel.activate(list.currentIndex)
            Keys.onEnterPressed: panel.activate(list.currentIndex)
            Keys.onDeletePressed: {
                if (list.currentIndex >= 0 && list.currentIndex < panel.filteredMarks.length)
                    panel.removeMark(panel.filteredMarks[list.currentIndex])
            }
            Keys.onPressed: (event) => {
                if (event.key === Qt.Key_Backspace && list.currentIndex >= 0 && list.currentIndex < panel.filteredMarks.length) {
                    panel.removeMark(panel.filteredMarks[list.currentIndex])
                    event.accepted = true
                }
            }
            Keys.onEscapePressed: panel.close()

            delegate: Column {
                id: row
                required property var modelData
                required property int index
                readonly property bool firstInSection: String(row.modelData.label || "") !== ""
                    && (row.index === 0 || String(panel.filteredMarks[row.index - 1].label || "") !== String(row.modelData.label || ""))
                readonly property bool selected: list.currentIndex === row.index && list.activeFocus
                width: ListView.view ? ListView.view.width : list.width

                Label {
                    visible: row.firstInSection
                    width: parent.width
                    leftPadding: 18
                    rightPadding: 18
                    topPadding: row.index === 0 ? 4 : 14
                    bottomPadding: 5
                    text: String(row.modelData.label || "")
                    textFormat: Text.PlainText
                    color: panel.look ? panel.look.muted : panel.palette.mid
                    font.pixelSize: 11
                    font.weight: Font.DemiBold
                    font.letterSpacing: 0.22
                    elide: Text.ElideRight
                }

                AbstractButton {
                    id: entry
                    width: parent.width
                    height: content.implicitHeight + 16
                    hoverEnabled: true
                    focusPolicy: Qt.NoFocus
                    Accessible.role: Accessible.ListItem
                    Accessible.name: row.modelData.kind === "bookmark"
                                   ? qsTr("Bookmark: %1").arg(String(row.modelData.quote || ""))
                                   : qsTr("Highlight: %1").arg(String(row.modelData.quote || ""))
                    onClicked: {
                        list.currentIndex = row.index
                        panel.activate(row.index)
                    }
                    background: Rectangle {
                        anchors.fill: parent
                        anchors.leftMargin: 8
                        anchors.rightMargin: 8
                        radius: Ui.radius(7, AppTheme.radius)
                        color: row.selected ? Ui.tint(panel.look ? panel.look.link : panel.palette.link, 0.16)
                             : entry.hovered ? Ui.tint(panel.look ? panel.look.fg : panel.palette.windowText, 0.05)
                             : "transparent"
                    }
                    contentItem: Item {
                        RowLayout {
                            id: content
                            x: 18
                            y: 8
                            width: parent.width - 30
                            spacing: 10
                            Rectangle {
                                Layout.fillHeight: true
                                Layout.preferredWidth: 3
                                visible: row.modelData.kind === "highlight"
                                radius: 1.5
                                color: panel.swatches[row.modelData.color] || panel.swatches.yellow
                            }
                            Glyph {
                                Layout.alignment: Qt.AlignTop
                                Layout.topMargin: 2
                                visible: row.modelData.kind === "bookmark"
                                Layout.preferredWidth: 15
                                Layout.preferredHeight: 15
                                path: Icons.bookmark
                                color: panel.look ? (panel.look.accentInk || panel.look.link) : panel.palette.link
                            }
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 4
                                Label {
                                    Layout.fillWidth: true
                                    text: row.modelData.kind === "bookmark"
                                          ? String(row.modelData.quote || "") + "…"
                                          : "“" + String(row.modelData.quote || "") + "”"
                                    textFormat: Text.PlainText
                                    color: panel.look ? panel.look.fg : panel.palette.windowText
                                    font.family: "Literata"
                                    font.pixelSize: 14
                                    wrapMode: Text.Wrap
                                    maximumLineCount: 4
                                    elide: Text.ElideRight
                                }
                                Label {
                                    Layout.fillWidth: true
                                    visible: String(row.modelData.note || "") !== ""
                                    text: String(row.modelData.note || "")
                                    textFormat: Text.PlainText
                                    color: panel.look ? panel.look.muted : panel.palette.mid
                                    font.pixelSize: 12
                                    wrapMode: Text.Wrap
                                    maximumLineCount: 6
                                    elide: Text.ElideRight
                                }
                            }
                            IconButton {
                                Layout.alignment: Qt.AlignTop
                                implicitWidth: 28
                                implicitHeight: 28
                                opacity: entry.hovered || row.selected ? 1 : 0
                                look: panel.look
                                glyph: Icons.trash
                                tone: panel.look ? panel.look.muted : panel.palette.mid
                                tip: qsTr("Remove")
                                onClicked: panel.removeMark(row.modelData)
                            }
                        }
                    }
                }
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 1
            visible: AppMarks.count > 0
            color: panel.look ? panel.look.line : panel.palette.dark
        }

        RowLayout {
            id: footerRow
            objectName: "marksFooterRow"
            Layout.fillWidth: true
            Layout.leftMargin: 16
            Layout.rightMargin: 16
            visible: AppMarks.count > 0
            spacing: 6
            Label {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                text: qsTr("%Ln marks", "", AppMarks.count)
                color: panel.look ? panel.look.muted : panel.palette.mid
                font.pixelSize: 12
                font.features: ({ "tnum": 1 })
                elide: Text.ElideRight
            }
            TextButton {
                id: exportBtn
                size: panel.width < 340 ? "compact" : "normal"
                ghost: true
                look: panel.look
                text: qsTr("Export…")
                Accessible.role: Accessible.Button
                Accessible.name: qsTr("Export highlights and notes")
                onClicked: exportMenu.popup(exportBtn, 0, -exportMenu.implicitHeight - 4)
            }
            TextButton {
                size: panel.width < 340 ? "compact" : "normal"
                look: panel.look
                text: qsTr("Copy as Markdown")
                Accessible.role: Accessible.Button
                Accessible.name: qsTr("Copy highlights and notes as Markdown")
                onClicked: {
                    AppReader.copyText(AppMarks.markdown(AppReader.title, AppReader.author))
                    panel.notify(qsTr("Your marks are copied"), "", null)
                }
            }
        }
    }
}
