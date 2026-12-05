pragma ComponentBehavior: Bound

import ClothboundCore
import QtCore
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../components"

import "../components/Icons.js" as Icons

// Settings › General: appearance, language, library preferences, folders,
// Notes & browser capture (Obsidian vault + bookmarklet), Backup & Sync,
// and full-text / semantic search indexes.
ColumnLayout {
    id: page

    property var toastHost: null
    property var libraryView: null

    signal openPageRequested(string pageId)

    spacing: 16

    Settings {
        id: appearance
        location: AppRuntime.settingsUrl
        category: "appearance"
        property string mode: "match"
        property string corners: "match"
        property bool desktopFont: false
        property bool reducedMotion: false
    }

    Settings {
        id: fallbackLibPrefs
        location: AppRuntime.settingsUrl
        category: "library"
        property string viewMode: "grid"
        property bool sidebarCollapsed: false
    }

    Settings {
        id: notesPrefs
        location: AppRuntime.settingsUrl
        category: "notes"
        property string vaultFolder: ""
    }

    readonly property string bookmarkletUrl: "javascript:(function(){location.href='clothbound://add?url='+encodeURIComponent(location.href);})();"
    property bool initialDesktopFont: false
    property int folderVersion: 0
    readonly property bool fontChanged: appearance.desktopFont !== page.initialDesktopFont
    readonly property string languageOverride: String(AppTranslator.languageOverride || "")
    readonly property var folderList: page.folderVersion >= 0 ? AppLibrary.folderStats() : []
    readonly property string currentViewMode: page.libraryView ? String(page.libraryView.viewMode || "grid") : fallbackLibPrefs.viewMode
    readonly property bool currentSidebarCollapsed: page.libraryView ? Boolean(page.libraryView.sidebarCollapsed) : fallbackLibPrefs.sidebarCollapsed

    function showToast(message, actionFn) {
        if (!page.toastHost)
            return
        if (actionFn !== undefined)
            page.toastHost.show(message, actionFn)
        else
            page.toastHost.show(message)
    }

    function shortPath(path) {
        if (!path)
            return ""
        return String(path).replace(/^\/home\/[^/]+/, "~")
    }

    function localPathFromUrl(url) {
        const raw = String(url || "").trim()
        if (raw.startsWith("file://"))
            return decodeURIComponent(raw.replace(/^file:\/\//, ""))
        return raw
    }

    // Accurate native display names for all 50 shipped locales (distinguishing
    // regional variants Qt.locale().nativeLanguageName collapses).
    readonly property var locales: [
        { code: "ar",    name: "العربية" },
        { code: "bg",    name: "Български" },
        { code: "bn",    name: "বাংলা" },
        { code: "ca",    name: "Català" },
        { code: "cs",    name: "Čeština" },
        { code: "da",    name: "Dansk" },
        { code: "de",    name: "Deutsch" },
        { code: "el",    name: "Ελληνικά" },
        { code: "en",    name: "English" },
        { code: "es-MX", name: "Español (México)" },
        { code: "et",    name: "Eesti" },
        { code: "fa",    name: "فارسی" },
        { code: "fi",    name: "Suomi" },
        { code: "fil",   name: "Filipino" },
        { code: "fr",    name: "Français" },
        { code: "ga",    name: "Gaeilge" },
        { code: "he",    name: "עברית" },
        { code: "hi",    name: "हिन्दी" },
        { code: "hr",    name: "Hrvatski" },
        { code: "hu",    name: "Magyar" },
        { code: "id",    name: "Bahasa Indonesia" },
        { code: "is",    name: "Íslenska" },
        { code: "it",    name: "Italiano" },
        { code: "ja",    name: "日本語" },
        { code: "ko",    name: "한국어" },
        { code: "lt",    name: "Lietuvių" },
        { code: "lv",    name: "Latviešu" },
        { code: "ms",    name: "Bahasa Melayu" },
        { code: "nl",    name: "Nederlands" },
        { code: "no",    name: "Norsk" },
        { code: "pl",    name: "Polski" },
        { code: "pt",    name: "Português" },
        { code: "pt-BR", name: "Português (Brasil)" },
        { code: "ro",    name: "Română" },
        { code: "ru",    name: "Русский" },
        { code: "si",    name: "සිංහල" },
        { code: "sk",    name: "Slovenčina" },
        { code: "sl",    name: "Slovenščina" },
        { code: "sr",    name: "Српски" },
        { code: "sv",    name: "Svenska" },
        { code: "sw",    name: "Kiswahili" },
        { code: "ta",    name: "தமிழ்" },
        { code: "th",    name: "ไทย" },
        { code: "tr",    name: "Türkçe" },
        { code: "uk",    name: "Українська" },
        { code: "ur",    name: "اردو" },
        { code: "uz",    name: "Oʻzbekcha" },
        { code: "vi",    name: "Tiếng Việt" },
        { code: "zh-CN", name: "简体中文" },
        { code: "zh-TW", name: "繁體中文" }
    ]

    function languageLabel(code) {
        const clean = String(code || "").replace("_", "-")
        for (let i = 0; i < page.locales.length; ++i)
            if (page.locales[i].code.toLowerCase() === clean.toLowerCase())
                return page.locales[i].name
        const base = clean.split("-")[0]
        for (let j = 0; j < page.locales.length; ++j)
            if (page.locales[j].code.toLowerCase() === base.toLowerCase())
                return page.locales[j].name
        return Qt.locale(clean).nativeLanguageName || clean
    }

    readonly property var sortOptions: [
        { value: "recent",   label: qsTr("Recently read") },
        { value: "title",    label: qsTr("Title") },
        { value: "author",   label: qsTr("Author") },
        { value: "series",   label: qsTr("Series") },
        { value: "added",    label: qsTr("Date added") },
        { value: "progress", label: qsTr("Progress") }
    ]

    Component.onCompleted: {
        page.initialDesktopFont = appearance.desktopFont
        if (appearance.corners !== AppTheme.corners)
            AppTheme.corners = appearance.corners
        if (appearance.reducedMotion && !AppTheme.reducedMotion)
            AppTheme.reducedMotion = true
    }

    Connections {
        target: AppLibrary
        function onFoldersChanged() { page.folderVersion++ }
        function onBooksChanged() { page.folderVersion++ }
    }

    Connections {
        target: AppPicker
        function onFolderChosen(url, tag) {
            const folderPath = page.localPathFromUrl(url)
            if (folderPath === "")
                return
            if (tag === "obsidian-vault") {
                notesPrefs.vaultFolder = folderPath
                page.showToast(qsTr("Obsidian vault set to %1").arg(page.shortPath(folderPath)))
            } else if (tag === "sync-folder") {
                AppSync.folder = folderPath
                page.showToast(qsTr("Sync folder set to %1").arg(page.shortPath(folderPath)))
            }
        }
    }

    SettingsCard {
        title: qsTr("Appearance")
        glyph: Icons.sun

        SettingsRow {
            title: qsTr("Light or dark")
            description: AppTheme.omarchyAvailable
                         ? (AppTheme.omarchy || appearance.mode !== "match"
                            ? qsTr("Match desktop follows your Omarchy theme as it changes.")
                            : qsTr("Match desktop follows your Omarchy theme as it changes; without one, Clothbound is dark."))
                         : qsTr("Match desktop follows your system dark or light preference as it changes.")
            Segmented {
                model: [{ value: "match", label: qsTr("Match desktop") },
                        { value: "dark", label: qsTr("Dark") },
                        { value: "light", label: qsTr("Light") }]
                current: AppTheme.appearance
                onActivated: (value) => { AppTheme.appearance = value; appearance.mode = value }
            }
        }
        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: AppTheme.hairline }
        SettingsRow {
            title: qsTr("Corners")
            description: AppTheme.hyprlandAvailable
                         ? qsTr("Match desktop follows Hyprland's window rounding. Override to Rounded or Sharp for Clothbound.")
                         : qsTr("Choose Rounded or Sharp corners across Clothbound, or Match desktop for default rounding.")
            Segmented {
                model: [{ value: "match", label: qsTr("Match desktop") },
                        { value: "rounded", label: qsTr("Rounded") },
                        { value: "sharp", label: qsTr("Sharp") }]
                current: AppTheme.corners
                onActivated: (value) => { AppTheme.corners = value; appearance.corners = value }
            }
        }
        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: AppTheme.hairline }
        SettingsRow {
            title: qsTr("Use the desktop's font")
            description: page.fontChanged ? qsTr("Takes effect the next time Clothbound starts.")
                                          : qsTr("Clothbound's interface is set in Inter. Books keep their own typeface.")
            Switch {
                Accessible.role: Accessible.CheckBox
                Accessible.name: qsTr("Use the desktop's font")
                checked: appearance.desktopFont
                onToggled: appearance.desktopFont = checked
            }
        }
        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: AppTheme.hairline }
        SettingsRow {
            title: qsTr("Reduce motion")
            description: qsTr("Replace sliding and fading transitions with quick, minimal motion across the app.")
            Switch {
                Accessible.role: Accessible.CheckBox
                Accessible.name: qsTr("Reduce motion")
                checked: AppTheme.reducedMotion
                onToggled: {
                    AppTheme.reducedMotion = checked
                    appearance.reducedMotion = checked
                }
            }
        }
        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: AppTheme.hairline }
        SettingsRow {
            title: qsTr("Language")
            description: page.languageOverride === ""
                         ? qsTr("Following your desktop language (%1). Choose any language below to switch immediately.").arg(page.languageLabel(AppTranslator.language))
                         : qsTr("Using %1 instead of your desktop language. Switch back to Follow desktop any time.").arg(page.languageLabel(AppTranslator.language))
            ComboBox {
                width: 220
                Accessible.role: Accessible.ComboBox
                Accessible.name: qsTr("Interface language")
                model: [qsTr("Follow desktop")].concat(page.locales.map(l => l.name))
                currentIndex: {
                    if (page.languageOverride === "")
                        return 0
                    const idx = page.locales.findIndex(l => l.code.toLowerCase() === page.languageOverride.toLowerCase())
                    return idx >= 0 ? idx + 1 : 0
                }
                onActivated: (index) => {
                    const nextCode = index === 0 ? "" : page.locales[index - 1].code
                    AppTranslator.setLanguage(nextCode)
                    page.showToast(nextCode === ""
                                   ? qsTr("Following desktop language")
                                   : qsTr("Language set to %1").arg(page.languageLabel(nextCode)))
                }
            }
        }
    }

    SettingsCard {
        title: qsTr("Library")
        glyph: Icons.books
        description: qsTr("How your library is arranged. Changes apply immediately and stay saved.")

        SettingsRow {
            title: qsTr("Default view")
            Segmented {
                model: [{ value: "grid", label: qsTr("Covers") },
                        { value: "list", label: qsTr("List") }]
                current: page.currentViewMode
                onActivated: (value) => {
                    if (page.libraryView)
                        page.libraryView.viewMode = value
                    else
                        fallbackLibPrefs.viewMode = value
                }
            }
        }
        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: AppTheme.hairline }
        SettingsRow {
            title: qsTr("Sort books by")
            ComboBox {
                width: 180
                Accessible.role: Accessible.ComboBox
                Accessible.name: qsTr("Sort books by")
                model: page.sortOptions.map(o => o.label)
                currentIndex: Math.max(0, page.sortOptions.findIndex(o => o.value === AppLibrary.works.sortOrder))
                onActivated: (index) => AppLibrary.works.sortOrder = page.sortOptions[index].value
            }
        }
        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: AppTheme.hairline }
        SettingsRow {
            title: qsTr("Group editions")
            description: qsTr("Combine multiple formats or editions of the same book into one shelf entry.")
            Switch {
                Accessible.role: Accessible.CheckBox
                Accessible.name: qsTr("Group editions")
                checked: AppLibrary.works.grouped
                onToggled: AppLibrary.works.grouped = checked
            }
        }
        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: AppTheme.hairline }
        SettingsRow {
            title: qsTr("Show library sidebar")
            description: qsTr("Keep shelves, collections, and reading statistics visible alongside your books.")
            Switch {
                Accessible.role: Accessible.CheckBox
                Accessible.name: qsTr("Show library sidebar")
                checked: !page.currentSidebarCollapsed
                onToggled: {
                    if (page.libraryView)
                        page.libraryView.sidebarCollapsed = !checked
                    else
                        fallbackLibPrefs.sidebarCollapsed = !checked
                }
            }
        }
    }

    SettingsCard {
        title: qsTr("Library folders")
        glyph: Icons.folder
        description: qsTr("Books in these folders are read where they are, never changed, and new ones are added each time Clothbound starts.")

        Repeater {
            model: page.folderList
            delegate: ColumnLayout {
                id: folderRow
                required property var modelData
                required property int index
                Layout.fillWidth: true
                spacing: 8

                Rectangle {
                    visible: folderRow.index > 0
                    Layout.fillWidth: true
                    Layout.preferredHeight: 1
                    color: AppTheme.hairline
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 10
                    Glyph {
                        Layout.preferredWidth: 16
                        Layout.preferredHeight: 16
                        path: Icons.folder
                        color: folderRow.modelData.exists ? AppTheme.ink3 : AppTheme.danger
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 1
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 6
                            Label {
                                Layout.maximumWidth: 260
                                text: folderRow.modelData.name
                                textFormat: Text.PlainText
                                color: folderRow.modelData.exists ? AppTheme.ink1 : AppTheme.danger
                                font.pixelSize: 13
                                font.weight: Font.Medium
                                elide: Text.ElideRight
                            }
                            Badge {
                                visible: !folderRow.modelData.exists
                                where: "cloud"
                                text: qsTr("Unavailable")
                            }
                        }
                        Label {
                            Layout.fillWidth: true
                            text: page.shortPath(folderRow.modelData.path)
                                  + " · " + qsTr("%n books", "", folderRow.modelData.books)
                            textFormat: Text.PlainText
                            color: AppTheme.ink3
                            font.pixelSize: 11
                            elide: Text.ElideMiddle
                        }
                    }
                    TextButton {
                        size: "compact"
                        ghost: true
                        visible: folderRow.modelData.exists
                        text: qsTr("Open")
                        onClicked: AppLibrary.openFolder(folderRow.modelData.path)
                    }
                    TextButton {
                        size: "compact"
                        text: qsTr("Remove")
                        onClicked: {
                            const removedPath = folderRow.modelData.path
                            const removedName = folderRow.modelData.name
                            AppLibrary.removeFolder(removedPath)
                            if (page.libraryView && typeof page.libraryView.showFolderRemovedToast === "function")
                                page.libraryView.showFolderRemovedToast(removedPath, removedName)
                            else
                                page.showToast(qsTr("Removed %1").arg(removedName))
                        }
                    }
                }
            }
        }

        Label {
            visible: page.folderList.length === 0
            Layout.fillWidth: true
            text: qsTr("No folders watched yet. Add a folder of EPUB or PDF books, or add individual book files.")
            color: AppTheme.ink3
            font.pixelSize: 13
            wrapMode: Text.Wrap
            lineHeight: 1.35
        }

        ColumnLayout {
            visible: AppLibrary.scanning
            Layout.fillWidth: true
            spacing: 6
            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                BusyIndicator { running: AppLibrary.scanning; implicitWidth: 14; implicitHeight: 14 }
                Label {
                    Layout.fillWidth: true
                    text: AppLibrary.scanTotal > 0
                          ? qsTr("Scanning library · %1 of %2").arg(AppLibrary.scanDone).arg(AppLibrary.scanTotal)
                          : qsTr("Looking for books…")
                    color: AppTheme.ink2
                    font.pixelSize: 12
                }
                TextButton { size: "compact"; text: qsTr("Stop"); onClicked: AppLibrary.cancelScan() }
            }
            ProgressBar {
                Layout.fillWidth: true
                indeterminate: AppLibrary.scanTotal <= 0
                value: AppLibrary.scanTotal > 0 ? AppLibrary.scanDone / AppLibrary.scanTotal : 0
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            TextButton {
                size: "compact"
                primary: page.folderList.length === 0
                text: qsTr("Add a folder…")
                glyph: Icons.plus
                onClicked: AppPicker.chooseFolders()
            }
            TextButton { size: "compact"; text: qsTr("Add books…"); onClicked: AppPicker.chooseBooks() }
            Item { Layout.fillWidth: true }
            TextButton {
                size: "compact"
                visible: page.folderList.length > 0 || AppLibrary.bookCount > 0
                text: AppLibrary.scanning ? qsTr("Looking…") : qsTr("Look for new books")
                enabled: !AppLibrary.scanning
                onClicked: AppLibrary.rescan()
            }
        }
    }

    // --- Notes export & Browser capture ------------------------------------
    SettingsCard {
        title: qsTr("Notes & browser capture")
        glyph: Icons.note

        SettingsRow {
            title: qsTr("Obsidian vault folder")
            description: notesPrefs.vaultFolder !== ""
                         ? qsTr("Saving Obsidian Markdown notes directly to %1.").arg(page.shortPath(notesPrefs.vaultFolder))
                         : qsTr("Optional folder so Marks › Export can save Obsidian Markdown notes in one click.")
            TextButton {
                size: "compact"
                glyph: Icons.folder
                text: notesPrefs.vaultFolder !== "" ? qsTr("Change…") : qsTr("Choose folder…")
                Accessible.role: Accessible.Button
                Accessible.name: qsTr("Choose Obsidian vault folder")
                onClicked: AppPicker.chooseSingleFolder(qsTr("Choose Obsidian vault folder"), "obsidian-vault")
            }
            TextButton {
                visible: notesPrefs.vaultFolder !== ""
                size: "compact"
                ghost: true
                text: qsTr("Clear")
                Accessible.role: Accessible.Button
                Accessible.name: qsTr("Clear Obsidian vault folder")
                onClicked: {
                    notesPrefs.vaultFolder = ""
                    page.showToast(qsTr("Cleared Obsidian vault folder"))
                }
            }
        }

        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: AppTheme.hairline }

        SettingsRow {
            title: qsTr("Browser capture")
            description: qsTr("Save web articles and arXiv papers from any browser via clothbound://add. Add the bookmarklet URL to your bookmarks bar.")
            TextButton {
                size: "compact"
                glyph: Icons.copy
                text: qsTr("Copy bookmarklet")
                Accessible.role: Accessible.Button
                Accessible.name: qsTr("Copy browser capture bookmarklet")
                onClicked: {
                    AppReader.copyText(page.bookmarkletUrl)
                    page.showToast(qsTr("Copied browser bookmarklet"))
                }
            }
        }
    }

    // --- Backup & Sync (AppSync) -------------------------------------------
    SettingsCard {
        title: qsTr("Backup & sync")
        glyph: Icons.tray
        description: qsTr("Sync reading progress, highlights, collections, and metadata edits through any synced folder (Syncthing, Nextcloud, Dropbox, or Git).")

        SettingsRow {
            title: qsTr("Sync folder")
            description: AppSync.folder !== ""
                         ? page.shortPath(AppSync.folder)
                         : qsTr("Choose a folder shared across your devices.")
            TextButton {
                size: "compact"
                glyph: Icons.folder
                text: AppSync.folder !== "" ? qsTr("Change…") : qsTr("Choose folder…")
                Accessible.role: Accessible.Button
                Accessible.name: qsTr("Choose sync folder")
                onClicked: AppPicker.chooseSingleFolder(qsTr("Choose sync folder"), "sync-folder")
            }
            TextButton {
                visible: AppSync.folder !== ""
                size: "compact"
                ghost: true
                text: qsTr("Clear")
                Accessible.role: Accessible.Button
                Accessible.name: qsTr("Clear sync folder")
                onClicked: {
                    AppSync.folder = ""
                    page.showToast(qsTr("Sync folder cleared"))
                }
            }
        }

        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: AppTheme.hairline }

        SettingsRow {
            enabled: AppSync.folder !== ""
            title: qsTr("Auto-sync changes")
            description: qsTr("Export book progress, marks, and collections to your sync folder automatically after edits.")
            Switch {
                Accessible.role: Accessible.CheckBox
                Accessible.name: qsTr("Auto-sync changes")
                checked: AppSync.autoSync
                onToggled: AppSync.autoSync = checked
            }
        }

        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: AppTheme.hairline }

        SettingsRow {
            enabled: AppSync.folder !== ""
            title: qsTr("Mirror Markdown notes")
            description: qsTr("Write human-readable Markdown copies of your highlights and notes inside the sync folder.")
            Switch {
                Accessible.role: Accessible.CheckBox
                Accessible.name: qsTr("Mirror Markdown notes")
                checked: AppSync.mirrorMarkdown
                onToggled: AppSync.mirrorMarkdown = checked
            }
        }

        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: AppTheme.hairline }

        SettingsRow {
            title: qsTr("KOReader .sdr sidecars")
            description: qsTr("Opt-in: read and write KOReader .sdr progress and highlights beside books. Watched book folders are untouched unless this is turned on.")
            Switch {
                Accessible.role: Accessible.CheckBox
                Accessible.name: qsTr("Enable KOReader sidecar sync")
                checked: AppSync.koreaderEnabled
                onToggled: AppSync.koreaderEnabled = checked
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            TextButton {
                size: "compact"
                primary: AppSync.folder !== ""
                enabled: AppSync.folder !== ""
                glyph: Icons.download
                text: qsTr("Export now")
                Accessible.role: Accessible.Button
                Accessible.name: qsTr("Export library state to sync folder")
                onClicked: {
                    AppSync.exportAll()
                    if (AppSync.lastError !== "")
                        page.showToast(AppSync.lastError)
                    else if (AppSync.lastSummary !== "")
                        page.showToast(AppSync.lastSummary)
                }
            }
            TextButton {
                size: "compact"
                enabled: AppSync.folder !== ""
                glyph: Icons.arrowUp
                text: qsTr("Import now")
                Accessible.role: Accessible.Button
                Accessible.name: qsTr("Import library state from sync folder")
                onClicked: {
                    AppSync.importAll()
                    if (AppSync.lastError !== "")
                        page.showToast(AppSync.lastError)
                    else if (AppSync.lastSummary !== "")
                        page.showToast(AppSync.lastSummary)
                }
            }
            Item { Layout.fillWidth: true }
        }

        Label {
            visible: AppSync.lastSummary !== ""
            Layout.fillWidth: true
            text: AppSync.lastSummary
            textFormat: Text.PlainText
            color: AppTheme.ink3
            font.pixelSize: 12
            wrapMode: Text.Wrap
        }

        Label {
            visible: AppSync.lastError !== ""
            Layout.fillWidth: true
            text: AppSync.lastError
            textFormat: Text.PlainText
            color: AppTheme.danger
            font.pixelSize: 12
            wrapMode: Text.Wrap
        }
    }

    SettingsCard {
        title: qsTr("Search inside books")
        glyph: Icons.search
        description: AppLibraryIndex.available
                     ? qsTr("Every book's words, kept on this computer so the palette (Ctrl+K) finds a passage in any book.")
                     : qsTr("This computer's SQLite has no full-text search (FTS5), so the palette searches titles, authors and notes only.")

        SettingsRow {
            visible: AppLibraryIndex.available
            title: AppLibraryIndex.indexing
                   ? qsTr("Reading books in · %1 of %2").arg(AppLibraryIndex.done.toLocaleString(Qt.locale(), 'f', 0))
                                                         .arg(AppLibraryIndex.total.toLocaleString(Qt.locale(), 'f', 0))
                   : qsTr("%n books searchable", "", AppLibraryIndex.bookCount)
            description: AppLibraryIndex.bookCount > 0
                         ? qsTr("%1 MB, in the cache; it can always be built again.")
                               .arg(Math.max(0.1, AppLibraryIndex.megabytes).toLocaleString(Qt.locale(), 'f', 1))
                         : qsTr("The index builds automatically as soon as books are in your library.")
            TextButton {
                size: "compact"
                text: qsTr("Rebuild")
                enabled: !AppLibraryIndex.indexing && AppLibrary.bookCount > 0
                onClicked: AppLibraryIndex.rebuild()
            }
        }
        ProgressBar {
            visible: AppLibraryIndex.available && AppLibraryIndex.indexing
            Layout.fillWidth: true
            indeterminate: AppLibraryIndex.total <= 0
            value: AppLibraryIndex.total > 0 ? AppLibraryIndex.done / AppLibraryIndex.total : 0
        }
        Rectangle {
            visible: AppLibraryIndex.available
            Layout.fillWidth: true
            Layout.preferredHeight: 1
            color: AppTheme.hairline
        }
        SettingsRow {
            title: qsTr("By meaning")
            description: !AppBookSearch.canSearchByMeaning
                         ? qsTr("Needs a search model, from a cloud provider or on this computer (Settings › Intelligence).")
                         : qsTr("A book is prepared the first time you search inside it by meaning (/ while reading); prepared books are searched together from the palette.")
            Label {
                visible: AppBookSearch.canSearchByMeaning
                anchors.verticalCenter: parent.verticalCenter
                text: qsTr("%n books prepared", "", AppBookSearch.booksPrepared)
                color: AppTheme.ink2
                font.pixelSize: 13
            }
            TextButton {
                visible: !AppBookSearch.canSearchByMeaning
                size: "compact"
                text: qsTr("Set up…")
                onClicked: page.openPageRequested("intelligence")
            }
        }
    }
}
