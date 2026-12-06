pragma ComponentBehavior: Bound
import QtCore
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ClothboundCore
import "../components"

import "../components/Icons.js" as Icons
import "../components/Ui.js" as Ui

// Choose a narrator: centered 680×620 app-chrome modal sheet over a dimmed page
// scrim. Browses, previews, downloads, and selects built-in and cloud voices
// with keyboard navigation (Up/Down, Space to preview, Enter to choose, Esc to
// close), plus collapsible Offline & M4B export and opt-in Labs Full-Cast.
FocusScope {
    id: panel

    property bool open: false; property bool offlineDrawerOpen: false; property var look
    property string sample: ""; property string query: ""; property string debouncedQuery: ""
    property bool resumeAfter: false; property string source: "builtin"; property string builtinFilter: "__book__"
    property bool allBuiltins: false; property string pendingVoice: ""; property string pendingPack: ""
    property int packsVersion: 0; property bool keyboardActive: false; property int hiddenBuiltinCount: 0
    property bool hasInstalledForBook: false

    signal closed()
    signal sampleWanted()
    signal listenRequested()
    signal showSettingsRequested(string section)
    signal toastMessage(string message)

    VoiceOfflineDrawer.VoiceHelpers { id: helper }
    Settings { id: labsSettings; location: AppRuntime.settingsUrl; category: "labs"; property bool fullCast: false }

    palette.window: AppTheme.raised; palette.windowText: AppTheme.ink1; palette.base: AppTheme.fill
    palette.alternateBase: AppTheme.fillHover; palette.text: AppTheme.ink1; palette.placeholderText: AppTheme.ink4
    palette.button: AppTheme.fill; palette.buttonText: AppTheme.ink1; palette.mid: AppTheme.ink3
    palette.midlight: AppTheme.hairline; palette.dark: AppTheme.separator; palette.light: AppTheme.overlay
    palette.shadow: AppTheme.shadow; palette.highlight: AppTheme.accent; palette.highlightedText: AppTheme.accentOn
    palette.link: AppTheme.accentInk; palette.linkVisited: AppTheme.accentSoft
    palette.toolTipBase: AppTheme.overlay; palette.toolTipText: AppTheme.ink1

    readonly property bool builtinVoice: String(AppNarration.voice || "").startsWith("builtin:")
    readonly property bool studioVoice: String(AppNarration.voice || "").startsWith("studio:")
    readonly property bool styleDisabled: panel.source === "builtin" || panel.builtinVoice
    readonly property bool typingInDesignField: {
        const focusItem = panel.Window.activeFocusItem
        if (!focusItem || focusItem === filterBar.searchField) return false
        const ti = focusItem as TextInput
        if (ti) return !ti.readOnly
        const te = focusItem as TextEdit
        return te ? !te.readOnly : false
    }
    readonly property var activeVoiceProvider: {
        const list = AppAi.cloudVoiceProviders || []
        const cur = AppAi.cloudVoiceProvider
        for (let i = 0; i < list.length; ++i)
            if (list[i].id === cur) return list[i]
        return list.length > 0 ? list[0] : ({
            id: cur || "gemini", name: cur === "openai" ? "OpenAI" : cur === "elevenlabs" ? "ElevenLabs" : "Gemini",
            hasKey: false, connected: false, supportsDesigner: false, supportsEconomy: false, economyLabel: "", economyDescription: ""
        })
    }
    readonly property bool activeVoiceProviderReady: !!panel.activeVoiceProvider.hasKey
        && AppAi.canSpeakWithProvider(String(panel.activeVoiceProvider.id || AppAi.cloudVoiceProvider))
    readonly property string activeProblem: panel.source === "builtin" && AppVoicePacks.supported
        ? AppVoicePacks.problem : panel.source === "cloud" ? AppVoices.problem : ""
    readonly property var builtinLanguageOptions: { void(panel.packsVersion); return helper.buildLanguageOptions(panel.open) }

    ListModel { id: voiceModel }

    Timer {
        id: searchDebounce
        interval: 160
        onTriggered: { panel.debouncedQuery = panel.query; panel.syncVoiceModel(); panel.resetListPosition() }
    }

    function updateQuery(text: string) {
        panel.query = text
        if (text.trim() === "") { searchDebounce.stop(); panel.debouncedQuery = ""; panel.syncVoiceModel(); panel.resetListPosition() }
        else searchDebounce.restart()
    }

    function syncVoiceModel() {
        if (!panel.open) return
        const next = []
        const q = panel.debouncedQuery.trim()
        if (panel.source === "builtin" && AppVoicePacks.supported) {
            const builtinsForBook = AppVoicePacks.voices(AppReader.language)
            const installedForBook = builtinsForBook.filter(v => !!v.installed)
            panel.hasInstalledForBook = installedForBook.length > 0
            const installedOnly = panel.builtinFilter === "__installed__"
            const langCode = panel.builtinFilter === "__book__" ? AppReader.language : installedOnly ? "" : panel.builtinFilter
            let list = AppVoicePacks.searchVoices(q, langCode, installedOnly)
            if (q === "" && panel.builtinFilter === "__book__" && !panel.allBuiltins && installedForBook.length > 0) {
                const compact = installedForBook.filter(v => !!v.recommended || String(v.id || "") === AppNarration.voice)
                list = compact.concat(list.filter(v => !v.installed).slice(0, 2))
                panel.hiddenBuiltinCount = Math.max(0, builtinsForBook.length - list.length)
            } else {
                panel.hiddenBuiltinCount = 0
            }
            let badgeCount = 0
            for (let i = 0; i < list.length; ++i) {
                const showBadge = q === "" && !!list[i].suggested && badgeCount < 2
                if (showBadge) badgeCount++
                next.push(helper.makeVoiceRow(list[i], "builtin", showBadge))
            }
        } else {
            panel.hiddenBuiltinCount = 0; panel.hasInstalledForBook = false
            if (q !== "") {
                const results = AppVoices.search(q, "", 120)
                for (let i = 0; i < results.length; ++i) next.push(helper.makeVoiceRow(results[i], "search", false))
            } else {
                const designed = AppVoices.designedVoices()
                for (let i = 0; i < designed.length; ++i) next.push(helper.makeVoiceRow(designed[i], "designed", false))
                const suggestions = AppVoices.suggestions(AppReader.language)
                const ordered = suggestions.filter(v => v.kind === "library").concat(suggestions.filter(v => v.kind === "classic"))
                let badgeCount = 0
                for (let i = 0; i < ordered.length; ++i) {
                    const showBadge = !!ordered[i].suggested && badgeCount < 2
                    if (showBadge) badgeCount++
                    next.push(helper.makeVoiceRow(ordered[i], ordered[i].kind === "library" ? "narrator" : "classic", showBadge))
                }
                if (panel.source === "cloud" && AppAi.canDesignVoicesFor(AppAi.cloudVoiceProvider)) {
                    next.push({
                        isDesign: true, section: "design", voiceId: "__design__", name: "", title: "", kind: "design",
                        accent: "", language: "", gender: "", note: "", summary: "", engine: "", packId: "",
                        provider: AppAi.cloudVoiceProvider, providerName: String(panel.activeVoiceProvider.name || ""),
                        packBytes: 0, installed: true, recommended: false, badgeSuggested: false, grade: "", quality: "", expiresMs: 0
                    })
                }
            }
        }
        const keys = ["isDesign", "section", "voiceId", "name", "title", "kind", "accent", "language", "gender",
                      "note", "summary", "engine", "packId", "provider", "providerName", "packBytes", "installed",
                      "recommended", "badgeSuggested", "grade", "quality", "expiresMs"]
        const shared = Math.min(voiceModel.count, next.length)
        for (let i = 0; i < shared; ++i) {
            const cur = voiceModel.get(i); const row = next[i]
            if (cur.voiceId === row.voiceId) {
                for (let k = 0; k < keys.length; ++k) { const key = keys[k]; if (cur[key] !== row[key]) voiceModel.setProperty(i, key, row[key]) }
            } else voiceModel.set(i, row)
        }
        if (voiceModel.count > next.length) voiceModel.remove(next.length, voiceModel.count - next.length)
        for (let i = voiceModel.count; i < next.length; ++i) voiceModel.append(next[i])
        if (voiceList.currentIndex >= voiceModel.count) voiceList.currentIndex = voiceModel.count - 1
    }

    onOpenChanged: if (panel.open) panel.syncVoiceModel()
    onSourceChanged: panel.syncVoiceModel()
    onBuiltinFilterChanged: panel.syncVoiceModel()
    onAllBuiltinsChanged: panel.syncVoiceModel()
    onPacksVersionChanged: panel.syncVoiceModel()

    function resetListPosition() {
        voiceList.positionViewAtBeginning()
        if (voiceModel.count === 0) { voiceList.currentIndex = -1; return }
        let activeIdx = -1
        for (let i = 0; i < voiceModel.count; ++i) {
            const entry = voiceModel.get(i)
            if (!entry.isDesign && entry.voiceId === AppNarration.voice) { activeIdx = i; break }
        }
        voiceList.currentIndex = activeIdx >= 0 ? activeIdx : 0
    }

    function switchSource(nextSource: string) {
        if (panel.source === nextSource) return
        AppVoices.stopPreview(); panel.source = nextSource; panel.keyboardActive = false
        if (nextSource === "cloud" && AppAi.canSpeakWithProvider(AppAi.cloudVoiceProvider))
            AppVoices.refresh(false, AppAi.cloudVoiceProvider)
        panel.resetListPosition()
    }

    function switchCloudProvider(providerId: string) {
        const target = String(providerId || "")
        if (target === "" || AppAi.cloudVoiceProvider === target) return
        AppVoices.stopPreview(); if (AppVoices.casting !== "") AppVoices.resetCasting()
        AppAi.cloudVoiceProvider = target
        if (AppAi.canSpeakWithProvider(target)) AppVoices.refresh(false, target)
        panel.keyboardActive = false; panel.syncVoiceModel(); panel.resetListPosition()
    }

    function moveHighlight(delta: int) {
        const count = voiceModel.count
        if (count <= 0) return
        panel.keyboardActive = true
        const cur = voiceList.currentIndex
        const next = cur < 0 ? (delta > 0 ? 0 : count - 1) : Math.max(0, Math.min(count - 1, cur + delta))
        voiceList.currentIndex = next
        voiceList.positionViewAtIndex(next, ListView.Contain)
    }

    function activateHighlighted() {
        const idx = voiceList.currentIndex
        if (idx < 0 || idx >= voiceModel.count) return
        const entry = voiceModel.get(idx)
        if (entry.isDesign) {
            if (AppVoices.casting === "") AppVoices.cast(AppReader.passageFrom(AppReader.chapter, 4000))
            return
        }
        if (entry.voiceId === "") return
        const cloudBlocked = entry.kind !== "builtin" && !AppAi.canSpeakWith(entry.voiceId)
        if (AppNarration.voice === entry.voiceId && (entry.kind !== "builtin" || entry.installed) && !cloudBlocked) {
            panel.startOrFinishListening()
            return
        }
        panel.chooseVoice(entry.voiceId, entry.title || entry.name, entry.kind, entry.installed, entry.packId)
    }

    function previewHighlighted() {
        const idx = voiceList.currentIndex
        if (idx < 0 || idx >= voiceModel.count) return
        const entry = voiceModel.get(idx)
        if (entry.isDesign || entry.voiceId === "") return
        if (entry.kind === "builtin" && !entry.installed) return
        if (entry.kind !== "builtin" && !AppAi.canSpeakWith(entry.voiceId)) return
        panel.preview(entry.voiceId)
    }

    function deleteHighlightedDesignedVoice(): bool {
        const idx = voiceList.currentIndex
        if (idx < 0 || idx >= voiceModel.count) return false
        const entry = voiceModel.get(idx)
        if (!entry || entry.isDesign || entry.kind !== "designed") return false
        const del = voiceList.itemAtIndex(idx) as VoiceListDelegate
        return del ? del.triggerForget() : false
    }

    function startOrFinishListening() {
        panel.resumeAfter = false
        AppVoices.stopPreview()
        const shouldResume = AppNarration.active && !AppNarration.playing
        const shouldStartPending = !AppNarration.active && AppNarration.hasPendingStart
        const shouldListen = !AppNarration.active && !AppNarration.hasPendingStart
        panel.close()
        if (shouldResume) AppNarration.resume()
        else if (shouldStartPending) AppNarration.startPending()
        else if (shouldListen) panel.listenRequested()
    }

    function openVoicesSettings() { panel.close(); panel.showSettingsRequested("listening") }

    function show(openOffline) {
        panel.open = true; panel.offlineDrawerOpen = openOffline === true; panel.keyboardActive = false
        searchDebounce.stop(); panel.query = ""; panel.debouncedQuery = ""
        panel.builtinFilter = AppReader.language !== "" ? "__book__" : ""
        const voiceId = String(AppNarration.voice || "")
        const voiceProv = helper.cloudProviderIdForVoice(voiceId)
        const explicitCloud = voiceId.startsWith("openai:") || voiceId.startsWith("elevenlabs:")
        if (!AppVoicePacks.supported || explicitCloud) {
            panel.source = "cloud"
            if (voiceProv !== "" && AppAi.cloudVoiceProvider !== voiceProv) AppAi.cloudVoiceProvider = voiceProv
        } else if (panel.builtinVoice || panel.studioVoice || !AppAi.hasAnyCloudSpeechKey) {
            panel.source = "builtin"
        } else {
            panel.source = "cloud"
            if (voiceProv !== "" && AppAi.canSpeakWithProvider(voiceProv) && AppAi.cloudVoiceProvider !== voiceProv)
                AppAi.cloudVoiceProvider = voiceProv
        }
        if (panel.source === "cloud" && AppAi.canSpeakWithProvider(AppAi.cloudVoiceProvider))
            AppVoices.refresh(false, AppAi.cloudVoiceProvider)
        panel.syncVoiceModel(); panel.resetListPosition(); panel.sampleWanted(); panel.forceActiveFocus()
    }

    function close() {
        if (!panel.open) return
        panel.open = false; panel.keyboardActive = false; AppVoices.stopPreview()
        if (panel.resumeAfter) { panel.resumeAfter = false; AppNarration.resume() }
        panel.closed()
    }
    Component.onDestruction: AppVoices.stopPreview()

    function preview(voiceId: string) {
        if (voiceId === "") return
        if (AppVoices.previewing === voiceId) { AppVoices.stopPreview(); return }
        if (AppNarration.playing) { AppNarration.pause(); panel.resumeAfter = true }
        AppVoices.preview(voiceId, panel.sample)
    }

    function chooseVoice(voiceId: string, displayName: string, kind: string, installed: bool, packId: string) {
        if (voiceId === "") return
        AppVoices.stopPreview()
        if (kind === "builtin" && !installed) {
            if (AppVoicePacks.busy) return
            panel.pendingVoice = voiceId; panel.pendingPack = packId; AppVoicePacks.installVoice(voiceId)
            return
        }
        if (kind !== "builtin" && !AppAi.canSpeakWith(voiceId)) return
        AppNarration.setVoice(voiceId, displayName)
    }

    Connections {
        target: AppVoicePacks
        function onChanged() { panel.packsVersion++ }
        function onFailed(message: string) { void(message); panel.pendingVoice = ""; panel.pendingPack = ""; panel.packsVersion++ }
        function onProgressChanged() {
            if (!AppVoicePacks.busy && panel.pendingVoice !== "") {
                const v = AppVoicePacks.voice(panel.pendingVoice)
                if (!v || !v.installed) { panel.pendingVoice = ""; panel.pendingPack = "" }
            }
        }
        function onReady(voiceId: string) {
            panel.packsVersion++
            if (voiceId !== panel.pendingVoice) return
            panel.pendingVoice = ""; panel.pendingPack = ""
            const voice = AppVoicePacks.voice(voiceId)
            if (voice && voice.id) AppNarration.setVoice(String(voice.id), String(voice.name || ""))
            if (!AppNarration.active && AppNarration.hasPendingStart) { panel.close(); AppNarration.startPending() }
        }
    }
    Connections { target: AppVoices; function onChanged() { panel.syncVoiceModel() } }
    Connections { target: AppReader; function onBookChanged() { panel.syncVoiceModel() } }
    Connections { target: AppNarration; function onVoiceChanged() { panel.syncVoiceModel() } }
    Connections { target: AppAi; function onChanged() { panel.syncVoiceModel() } }

    Keys.onEscapePressed: (event) => {
        if (filterBar.searchField.activeFocus && panel.query !== "") { panel.updateQuery(""); event.accepted = true; return }
        panel.close(); event.accepted = true
    }
    Keys.onDownPressed: (event) => { if (!panel.typingInDesignField) { panel.moveHighlight(1); event.accepted = true } }
    Keys.onUpPressed: (event) => { if (!panel.typingInDesignField) { panel.moveHighlight(-1); event.accepted = true } }
    Keys.onReturnPressed: (event) => { if (!panel.typingInDesignField) { panel.activateHighlighted(); event.accepted = true } }
    Keys.onEnterPressed: (event) => { if (!panel.typingInDesignField) { panel.activateHighlighted(); event.accepted = true } }
    Keys.onPressed: (event) => {
        if (panel.typingInDesignField) return
        if (event.key === Qt.Key_Space && !filterBar.searchField.activeFocus) { panel.previewHighlighted(); event.accepted = true; return }
        if ((event.key === Qt.Key_Delete || event.key === Qt.Key_Backspace) && !filterBar.searchField.activeFocus) {
            if (panel.deleteHighlightedDesignedVoice()) { event.accepted = true; return }
        }
        if ((event.key === Qt.Key_F && (event.modifiers & Qt.ControlModifier))
            || (event.key === Qt.Key_Slash && event.modifiers === Qt.NoModifier && !filterBar.searchField.activeFocus)) {
            filterBar.searchField.forceActiveFocus(); filterBar.searchField.selectAll(); event.accepted = true
        }
    }

    x: 0; y: 0; z: 10
    width: panel.parent ? panel.parent.width : 0; height: panel.parent ? panel.parent.height : 0
    visible: panel.opacity > 0.01; opacity: panel.open ? 1 : 0
    Accessible.role: Accessible.Dialog; Accessible.name: qsTr("Choose a narrator")
    Behavior on opacity { NumberAnimation { duration: AppTheme.reducedMotion ? 0 : (panel.open ? 180 : 130); easing.type: Easing.OutCubic } }

    Rectangle {
        anchors.fill: parent
        color: AppTheme.light ? Qt.rgba(24 / 255, 20 / 255, 14 / 255, 0.34) : Qt.rgba(24 / 255, 20 / 255, 14 / 255, 0.42)
        MouseArea { anchors.fill: parent; acceptedButtons: Qt.AllButtons; onClicked: panel.close(); onWheel: (wheel) => wheel.accepted = true }
    }

    component VoiceRow: AbstractButton {
        id: row
        property string voiceId: ""; property string voiceName: ""; property string voiceTitle: ""
        property string voiceKind: ""; property string voiceAccent: ""; property string voiceGender: ""
        property string voiceNote: ""; property string voiceSummary: ""; property string voiceEngine: ""
        property string voiceProvider: ""; property string voiceProviderName: ""
        property string packId: ""; property real packBytes: 0; property bool installed: false
        property real expiresMs: 0; property bool badgeSuggested: false; property bool keyboardHighlighted: false
        property bool confirming: false

        readonly property string displayName: row.voiceTitle !== "" ? row.voiceTitle : row.voiceName
        readonly property bool chosen: AppNarration.voice === row.voiceId
        readonly property bool previewingThis: row.voiceId !== "" && AppVoices.previewing === row.voiceId
        readonly property bool needsDownload: row.voiceKind === "builtin" && !row.installed
        readonly property bool downloadingThis: AppVoicePacks.busy && row.needsDownload && panel.pendingVoice === row.voiceId
        readonly property bool needsKey: {
            void(AppAi.cloudVoiceProviders)
            return row.voiceKind !== "builtin" && !AppAi.canSpeakWith(row.voiceId)
        }
        readonly property string accentTag: helper.voiceAccentTag(row.displayName, row.voiceAccent, row.voiceGender)
        readonly property string subtitleText: {
            void(AppLocalSpeech.averageSpeed)
            return helper.voiceSubtitle(row.voiceKind, row.voiceId, row.voiceEngine, row.voiceNote,
                                        row.voiceSummary, row.installed, row.packBytes, row.expiresMs, row.voiceProviderName)
        }

        Timer { running: row.confirming; interval: 4000; onTriggered: row.confirming = false }

        function triggerForget() {
            if (row.voiceKind !== "designed") return
            if (!row.confirming) { row.confirming = true; return }
            row.confirming = false
            if (AppNarration.voice === row.voiceId) {
                if (row.voiceProvider === "openai") AppNarration.setVoice("openai:marin", "Marin")
                else if (row.voiceProvider === "elevenlabs") {
                    const fallback = AppVoices.suggestions(AppReader.language)
                    const first = fallback.length > 0 ? fallback[0] : null
                    if (first && first.id) AppNarration.setVoice(String(first.id), String(first.title || first.name || ""))
                    else AppNarration.setVoice("sulafat", "Sulafat")
                } else AppNarration.setVoice("sulafat", "Sulafat")
            }
            AppVoices.forget(row.voiceId)
        }

        implicitHeight: Math.max(52, rowLayout.implicitHeight + 14)
        hoverEnabled: true; focusPolicy: Qt.TabFocus
        Accessible.role: Accessible.ListItem
        Accessible.name: row.displayName + (row.accentTag !== "" ? ", " + row.accentTag : "")
        Accessible.checked: row.chosen
        onClicked: panel.chooseVoice(row.voiceId, row.displayName, row.voiceKind, row.installed, row.packId)
        onHoveredChanged: if (row.hovered) panel.keyboardActive = false
        Keys.onPressed: (event) => {
            if (row.voiceKind === "designed" && (event.key === Qt.Key_Delete || event.key === Qt.Key_Backspace)) {
                row.triggerForget(); event.accepted = true
            } else if (row.confirming && event.key === Qt.Key_Escape) {
                row.confirming = false; event.accepted = true
            }
        }

        background: Rectangle {
            radius: Ui.radius(10, AppTheme.radius)
            color: row.chosen ? Ui.tint(AppTheme.ink1, 0.08)
                 : row.previewingThis ? Ui.tint(AppTheme.accent, 0.08)
                 : row.keyboardHighlighted || row.pressed ? Ui.tint(AppTheme.ink1, 0.06)
                 : row.hovered ? Ui.tint(AppTheme.ink1, 0.04) : "transparent"
            border.width: row.previewingThis ? 1 : row.keyboardHighlighted ? 1.5 : 0
            border.color: row.previewingThis ? Ui.tint(AppTheme.accent, 0.35) : Ui.tint(AppTheme.accent, 0.65)
            Behavior on color { enabled: !AppTheme.reducedMotion; ColorAnimation { duration: 100 } }
            Rectangle { anchors.fill: parent; anchors.margins: -2; visible: row.visualFocus; radius: Ui.radius(12, AppTheme.radius); color: "transparent"; border.width: 2; border.color: AppTheme.accent }
        }

        contentItem: RowLayout {
            id: rowLayout; spacing: 12
            Rectangle {
                Layout.leftMargin: 10; Layout.preferredWidth: 34; Layout.preferredHeight: 34; Layout.alignment: Qt.AlignVCenter
                radius: 17; color: helper.avatarColor(row.displayName || row.voiceId)
                Label { anchors.centerIn: parent; text: (row.displayName || "?").charAt(0).toUpperCase(); color: "#F2F2F3"; font.pixelSize: 13; font.weight: Font.DemiBold }
            }
            ColumnLayout {
                Layout.fillWidth: true; Layout.minimumWidth: 0; Layout.alignment: Qt.AlignVCenter; spacing: 2
                RowLayout {
                    Layout.fillWidth: true; spacing: 8
                    Label { text: row.displayName; color: AppTheme.ink1; font.pixelSize: 13; font.weight: Font.DemiBold; elide: Text.ElideRight; Layout.maximumWidth: 200 }
                    Label { visible: row.accentTag !== ""; text: row.accentTag; color: AppTheme.ink3; font.pixelSize: 13; elide: Text.ElideRight; Layout.maximumWidth: 160 }
                    Rectangle {
                        visible: row.badgeSuggested; Layout.alignment: Qt.AlignVCenter
                        implicitWidth: suitsLabel.implicitWidth + 12; implicitHeight: 17; radius: 9; color: AppTheme.accentSoft
                        Label { id: suitsLabel; anchors.centerIn: parent; text: qsTr("Suits this book"); color: AppTheme.light ? AppTheme.accentInk : "#D6E2FB"; font.pixelSize: 10; font.weight: Font.DemiBold }
                    }
                    Item { Layout.fillWidth: true }
                }
                Label { Layout.fillWidth: true; text: row.subtitleText; color: AppTheme.ink4; font.pixelSize: 12; elide: Text.ElideRight }
            }
            AbstractButton {
                id: forgetButton
                visible: row.voiceKind === "designed"
                         && (row.hovered || row.activeFocus || row.keyboardHighlighted || forgetButton.activeFocus || row.confirming)
                Layout.alignment: Qt.AlignVCenter; implicitHeight: 28; implicitWidth: row.confirming ? confirmLabel.implicitWidth + 16 : 28
                hoverEnabled: true; focusPolicy: Qt.TabFocus
                Accessible.role: Accessible.Button
                Accessible.name: row.confirming ? qsTr("Confirm delete %1").arg(row.displayName) : qsTr("Delete %1").arg(row.displayName)
                background: Rectangle {
                    radius: Ui.radius(6, AppTheme.radius)
                    color: row.confirming ? Ui.tint(AppTheme.danger, 0.2) : forgetButton.hovered ? AppTheme.fillHover : "transparent"
                    border.width: forgetButton.visualFocus ? 2 : 0; border.color: AppTheme.accent
                }
                contentItem: Item {
                    Glyph { anchors.centerIn: parent; visible: !row.confirming; width: 15; height: 15; path: Icons.trash; color: AppTheme.ink3 }
                    Label { id: confirmLabel; anchors.centerIn: parent; visible: row.confirming; text: qsTr("Delete"); color: AppTheme.danger; font.pixelSize: 12; font.weight: Font.DemiBold }
                }
                onClicked: row.triggerForget()
                ToolTip.visible: forgetButton.hovered && !row.confirming; ToolTip.text: qsTr("Delete this voice (Del)"); ToolTip.delay: 600
            }
            VoiceFullCastSection.PreviewButton {
                visible: !row.needsDownload; Layout.alignment: Qt.AlignVCenter
                voiceId: row.voiceId; enabled: !row.needsKey
                disabledTip: qsTr("Add your %1 API key to preview").arg(row.voiceProviderName !== "" ? row.voiceProviderName : String(panel.activeVoiceProvider.name || qsTr("cloud")))
                onPreviewRequested: (vid) => panel.preview(vid)
            }
            Item {
                visible: row.downloadingThis; Layout.alignment: Qt.AlignVCenter; Layout.preferredWidth: 30; Layout.preferredHeight: 30
                BusyIndicator { anchors.centerIn: parent; implicitWidth: 22; implicitHeight: 22; running: row.downloadingThis }
            }
            AbstractButton {
                id: dlRowBtn
                visible: row.needsDownload && !row.downloadingThis
                Layout.alignment: Qt.AlignVCenter; implicitWidth: 30; implicitHeight: 30
                hoverEnabled: true; focusPolicy: Qt.TabFocus; enabled: !AppVoicePacks.busy; opacity: dlRowBtn.enabled ? 1.0 : 0.38
                Accessible.role: Accessible.Button; Accessible.name: qsTr("Download this voice")
                onClicked: panel.chooseVoice(row.voiceId, row.displayName, row.voiceKind, row.installed, row.packId)
                background: Rectangle { radius: 15; color: dlRowBtn.enabled && dlRowBtn.pressed ? AppTheme.fillPressed : dlRowBtn.enabled && dlRowBtn.hovered ? AppTheme.fillHover : AppTheme.fill }
                contentItem: Item { Glyph { anchors.centerIn: parent; width: 14; height: 14; path: Icons.download; color: AppTheme.ink3 } }
                HoverHandler { cursorShape: dlRowBtn.enabled ? Qt.PointingHandCursor : Qt.ArrowCursor }
                ToolTip.visible: dlRowBtn.hovered; ToolTip.text: AppVoicePacks.busy ? qsTr("Wait for the current download to finish") : qsTr("Download this voice"); ToolTip.delay: 500
            }
            Item {
                Layout.preferredWidth: 18; Layout.preferredHeight: 18; Layout.rightMargin: 10; Layout.alignment: Qt.AlignVCenter
                Glyph { anchors.centerIn: parent; visible: row.chosen; width: 16; height: 16; stroke: 2.6; path: Icons.check; color: AppTheme.accent }
            }
        }
    }

    component VoiceListDelegate: Item {
        id: delWrap
        required property int index; required property bool isDesign; required property string voiceId
        required property string name; required property string title; required property string kind
        required property string accent; required property string gender; required property string note
        required property string summary; required property string engine; required property string packId
        required property string provider; required property string providerName
        required property real packBytes; required property bool installed; required property bool badgeSuggested
        required property real expiresMs

        readonly property bool kbHighlight: panel.keyboardActive && voiceList.currentIndex === delWrap.index
        function triggerForget(): bool {
            if (!delWrap.isDesign && delWrap.kind === "designed") { voiceItem.triggerForget(); return true }
            return false
        }

        width: voiceList.width
        height: delWrap.isDesign ? designLoader.implicitHeight : voiceItem.implicitHeight

        VoiceRow {
            id: voiceItem
            visible: !delWrap.isDesign; x: 14; width: delWrap.width - 28
            voiceId: delWrap.voiceId; voiceName: delWrap.name; voiceTitle: delWrap.title
            voiceKind: delWrap.kind; voiceAccent: delWrap.accent; voiceGender: delWrap.gender
            voiceNote: delWrap.note; voiceSummary: delWrap.summary; voiceEngine: delWrap.engine
            voiceProvider: delWrap.provider; voiceProviderName: delWrap.providerName
            packId: delWrap.packId; packBytes: delWrap.packBytes; installed: delWrap.installed
            expiresMs: delWrap.expiresMs; badgeSuggested: delWrap.badgeSuggested; keyboardHighlighted: delWrap.kbHighlight
        }
        Loader {
            id: designLoader
            active: delWrap.isDesign; visible: designLoader.active; x: 14; width: delWrap.width - 28
            sourceComponent: designNarratorComp
            Binding { when: designLoader.status === Loader.Ready; target: designLoader.item; property: "width"; value: designLoader.width }
            Binding { when: designLoader.status === Loader.Ready; target: designLoader.item; property: "keyboardHighlighted"; value: delWrap.kbHighlight }
        }
    }

    Component {
        id: designNarratorComp
        VoiceFullCastSection.DesignNarratorEntry {
            onChooseVoiceRequested: (vid, displayName) => panel.chooseVoice(vid, displayName, "designed", true, "")
        }
    }

    // --- Centered 680×620 App-Chrome Modal Sheet ---
    Rectangle {
        id: sheetCard
        anchors.centerIn: parent
        width: Math.min(680, Math.max(380, panel.width - 48))
        height: Math.min(620, Math.max(420, panel.height - 64))
        radius: Ui.radius(16, AppTheme.radius); color: AppTheme.raised
        border.width: 1; border.color: AppTheme.hairline
        scale: panel.open || AppTheme.reducedMotion ? 1.0 : 0.97
        transform: Translate {
            y: panel.open || AppTheme.reducedMotion ? 0 : 8
            Behavior on y { enabled: !AppTheme.reducedMotion; NumberAnimation { duration: 210; easing.type: Easing.OutCubic } }
        }
        Behavior on scale { enabled: !AppTheme.reducedMotion; NumberAnimation { duration: 210; easing.type: Easing.OutCubic } }

        Repeater {
            model: [{ spread: 2, yOff: 4, alpha: 0.30 }, { spread: 6, yOff: 9, alpha: 0.18 }, { spread: 12, yOff: 15, alpha: 0.09 }]
            delegate: Rectangle {
                required property var modelData
                z: -1; x: -modelData.spread; y: modelData.yOff
                width: sheetCard.width + modelData.spread * 2; height: sheetCard.height + modelData.spread
                radius: sheetCard.radius > 0 ? sheetCard.radius + modelData.spread : 0
                color: AppTheme.shadow; opacity: modelData.alpha
            }
        }
        MouseArea { anchors.fill: parent; acceptedButtons: Qt.AllButtons; onWheel: (wheel) => wheel.accepted = true }

        ColumnLayout {
            anchors.fill: parent; spacing: 0

            // === 1. Fixed Header ===
            VoiceOfflineDrawer.PanelHeader {
                Layout.fillWidth: true; source: panel.source; offlineDrawerOpen: panel.offlineDrawerOpen
                cloudSubtitle: panel.activeVoiceProviderReady ? String(panel.activeVoiceProvider.name || qsTr("Connected")) : qsTr("Needs your key")
                onToggleOfflineDrawer: panel.offlineDrawerOpen = !panel.offlineDrawerOpen
                onCloseRequested: panel.close(); onSourceSelected: (nextSource) => panel.switchSource(nextSource)
            }

            // === 2. Offline Drawer + Cloud Provider Bar + Filter Bar + Banners + Virtualized List ===
            Item {
                Layout.fillWidth: true; Layout.fillHeight: true; clip: true
                ColumnLayout {
                    anchors.fill: parent; spacing: 0

                    Loader {
                        id: offlineDrawerLoader
                        active: panel.open && (panel.offlineDrawerOpen || AppDownload.active || AppAudiobook.busy)
                        visible: panel.offlineDrawerOpen && offlineDrawerLoader.active
                        Layout.fillWidth: true; Layout.leftMargin: 18; Layout.rightMargin: 18; Layout.topMargin: 10
                        Layout.preferredHeight: offlineDrawerLoader.visible ? offlineDrawerLoader.implicitHeight : 0
                        sourceComponent: VoiceOfflineDrawer { onToastMessage: (msg) => panel.toastMessage(msg) }
                    }

                    RowLayout {
                        visible: panel.source === "cloud" && AppAi.cloudVoiceProviders.length > 0
                        Layout.fillWidth: true; Layout.leftMargin: 22; Layout.rightMargin: 18; Layout.topMargin: 10; spacing: 6
                        Repeater {
                            model: AppAi.cloudVoiceProviders
                            delegate: AbstractButton {
                                id: cpBtn
                                required property var modelData
                                readonly property bool selected: AppAi.cloudVoiceProvider === String(cpBtn.modelData.id || "")
                                hoverEnabled: true; focusPolicy: Qt.TabFocus
                                implicitWidth: cpRow.implicitWidth + 18; implicitHeight: 26
                                Accessible.role: Accessible.RadioButton; Accessible.checked: cpBtn.selected
                                Accessible.name: String(cpBtn.modelData.name || cpBtn.modelData.id || "")
                                HoverHandler { cursorShape: Qt.PointingHandCursor }
                                onClicked: panel.switchCloudProvider(String(cpBtn.modelData.id || ""))
                                background: Rectangle {
                                    radius: Ui.radius(6, AppTheme.radius)
                                    color: cpBtn.selected ? AppTheme.accentSoft : cpBtn.hovered ? Ui.tint(AppTheme.ink1, 0.07) : Ui.tint(AppTheme.ink1, 0.04)
                                    border.width: 1; border.color: cpBtn.selected ? Ui.tint(AppTheme.accent, 0.55) : Ui.tint(AppTheme.ink1, 0.08)
                                    Behavior on color { enabled: !AppTheme.reducedMotion; ColorAnimation { duration: 100 } }
                                    Rectangle { anchors.fill: parent; anchors.margins: -2; visible: cpBtn.visualFocus; radius: Ui.radius(8, AppTheme.radius); color: "transparent"; border.width: 2; border.color: AppTheme.accent }
                                }
                                contentItem: Item {
                                    Row {
                                        id: cpRow; anchors.centerIn: parent; spacing: 5
                                        Rectangle { visible: !!cpBtn.modelData.hasKey; anchors.verticalCenter: parent.verticalCenter; width: 6; height: 6; radius: 3; color: AppTheme.positive }
                                        Label { anchors.verticalCenter: parent.verticalCenter; text: String(cpBtn.modelData.name || cpBtn.modelData.id || ""); color: cpBtn.selected ? AppTheme.accentInk : AppTheme.ink2; font.pixelSize: 12; font.weight: cpBtn.selected ? Font.DemiBold : Font.Normal }
                                    }
                                }
                            }
                        }
                        Item { Layout.fillWidth: true }
                    }

                    VoiceOfflineDrawer.FilterBar {
                        id: filterBar
                        Layout.fillWidth: true; Layout.leftMargin: 22; Layout.rightMargin: 18
                        Layout.topMargin: panel.source === "cloud" && AppAi.cloudVoiceProviders.length > 0 ? 8 : 10; Layout.bottomMargin: 8
                        source: panel.source; query: panel.query; builtinFilter: panel.builtinFilter
                        providerName: String(panel.activeVoiceProvider.name || ""); cloudReady: panel.activeVoiceProviderReady
                        languageOptions: panel.builtinLanguageOptions
                        onFilterSelected: (code) => { panel.builtinFilter = code; panel.allBuiltins = true; panel.resetListPosition() }
                        onQueryChangedByUser: (text) => panel.updateQuery(text)
                        onMoveHighlight: (delta) => panel.moveHighlight(delta)
                        onActivateHighlighted: panel.activateHighlighted(); onEscapeSearch: panel.forceActiveFocus()
                    }

                    VoiceOfflineDrawer.PackProgressCard {
                        visible: AppVoicePacks.supported && AppVoicePacks.busy
                        Layout.fillWidth: true; Layout.leftMargin: 18; Layout.rightMargin: 18; Layout.bottomMargin: 8
                        onCancelRequested: { panel.pendingVoice = ""; panel.pendingPack = ""; AppVoicePacks.cancel() }
                    }

                    VoiceOfflineDrawer.ProblemBanner {
                        visible: panel.activeProblem !== ""
                        Layout.fillWidth: true; Layout.leftMargin: 18; Layout.rightMargin: 18; Layout.bottomMargin: 8
                        message: panel.activeProblem
                        showRetry: panel.source === "cloud" && panel.activeVoiceProviderReady && !AppVoices.loading
                        onRetryRequested: AppVoices.refresh(true, AppAi.cloudVoiceProvider)
                    }

                    Rectangle {
                        id: langCautionCard
                        readonly property bool showCaution: panel.source === "cloud"
                            && AppAi.cloudVoiceProvider === "openai"
                            && AppReader.language !== ""
                            && !AppVoices.providerSupportsLanguage("openai", AppReader.language)
                        readonly property string recommendedProvider: AppAi.canSpeakWithProvider("gemini") ? "gemini"
                            : AppAi.canSpeakWithProvider("elevenlabs") ? "elevenlabs" : ""
                        visible: langCautionCard.showCaution
                        Layout.fillWidth: true; Layout.leftMargin: 18; Layout.rightMargin: 18; Layout.bottomMargin: 8
                        implicitHeight: langCautionRow.implicitHeight + 16
                        radius: Ui.radius(8, AppTheme.radius)
                        color: Ui.tint(AppTheme.accent, 0.08)
                        border.width: 1; border.color: Ui.tint(AppTheme.accent, 0.22)
                        RowLayout {
                            id: langCautionRow
                            anchors.fill: parent; anchors.margins: 8; spacing: 10
                            Label {
                                Layout.fillWidth: true
                                text: qsTr("OpenAI voices work best for English and European languages and may mispronounce this book's language. Gemini or ElevenLabs are recommended here.")
                                color: AppTheme.ink2; font.pixelSize: 12; lineHeight: 1.4; wrapMode: Text.Wrap
                            }
                            TextButton {
                                visible: langCautionCard.recommendedProvider !== ""
                                size: "compact"; primary: true
                                text: langCautionCard.recommendedProvider === "gemini"
                                      ? qsTr("Use Gemini") : qsTr("Use ElevenLabs")
                                Accessible.role: Accessible.Button
                                onClicked: panel.switchCloudProvider(langCautionCard.recommendedProvider)
                            }
                        }
                    }

                    ListView {
                        id: voiceList
                        Layout.fillWidth: true; Layout.fillHeight: true; clip: true
                        boundsBehavior: Flickable.StopAtBounds; maximumFlickVelocity: 4500; flickDeceleration: 2200
                        pixelAligned: true; topMargin: 2; bottomMargin: 8; spacing: 3; cacheBuffer: 360
                        highlightFollowsCurrentItem: false
                        model: voiceModel
                        delegate: VoiceListDelegate {}
                        ScrollBar.vertical: ScrollBar {}
                        SmoothWheel { stepSize: 110 }

                        header: Item {
                            id: listHeader
                            readonly property bool showFullCast: panel.open && labsSettings.fullCast && AppCast.available
                            readonly property bool hasHeader: (panel.source === "cloud" && (!panel.activeVoiceProviderReady || AppVoices.loading)) || listHeader.showFullCast
                            width: voiceList.width; visible: listHeader.hasHeader
                            implicitHeight: listHeader.hasHeader ? headerCards.implicitHeight + 10 : 0; height: listHeader.implicitHeight
                            ColumnLayout {
                                id: headerCards; x: 14; y: 2; width: listHeader.width - 28; spacing: 8
                                VoiceOfflineDrawer.GeminiKeyCard {
                                    Layout.fillWidth: true; visible: panel.source === "cloud" && !panel.activeVoiceProviderReady
                                    providerId: String(panel.activeVoiceProvider.id || "")
                                    providerName: String(panel.activeVoiceProvider.name || qsTr("Cloud"))
                                    onAddKeyRequested: panel.openVoicesSettings()
                                    onUseOfflineRequested: panel.switchSource("builtin")
                                }
                                RowLayout {
                                    Layout.fillWidth: true; Layout.leftMargin: 8; Layout.rightMargin: 8
                                    visible: panel.source === "cloud" && AppVoices.loading; spacing: 8
                                    BusyIndicator { implicitWidth: 16; implicitHeight: 16; running: panel.source === "cloud" && AppVoices.loading }
                                    Label { Layout.fillWidth: true; text: qsTr("Fetching %1 voices…").arg(String(panel.activeVoiceProvider.name || "")); color: AppTheme.ink3; font.pixelSize: 12 }
                                }
                                Loader {
                                    id: fullCastLoader
                                    active: listHeader.showFullCast; visible: fullCastLoader.active; Layout.fillWidth: true
                                    sourceComponent: VoiceFullCastSection {}
                                }
                            }
                        }

                        footer: Item {
                            id: listFooter
                            readonly property bool showEmpty: voiceModel.count === 0 && !(panel.source === "cloud" && (AppVoices.loading || !panel.activeVoiceProviderReady))
                            readonly property bool showMoreBtn: panel.hiddenBuiltinCount > 0
                                || (panel.source === "builtin" && panel.builtinFilter === "__book__"
                                    && panel.debouncedQuery.trim() === "" && panel.allBuiltins && panel.hasInstalledForBook)
                            readonly property bool showEconomy: panel.source === "cloud" && panel.activeVoiceProviderReady
                                && !!panel.activeVoiceProvider.supportsEconomy && panel.debouncedQuery.trim() === ""
                            readonly property bool hasFooter: listFooter.showEmpty || listFooter.showMoreBtn || listFooter.showEconomy
                            width: voiceList.width; visible: listFooter.hasFooter
                            implicitHeight: listFooter.hasFooter ? footerCol.implicitHeight + 12 : 0; height: listFooter.implicitHeight
                            ColumnLayout {
                                id: footerCol; x: 14; y: 6; width: listFooter.width - 28; spacing: 8
                                RowLayout {
                                    Layout.fillWidth: true; Layout.leftMargin: 8; Layout.rightMargin: 8; visible: listFooter.showEmpty; spacing: 8
                                    Label {
                                        Layout.fillWidth: true; color: AppTheme.ink3; font.pixelSize: 12
                                        text: panel.debouncedQuery.trim() !== "" ? qsTr("No voice matches.")
                                            : panel.source === "cloud" ? qsTr("No %1 voices available yet.").arg(String(panel.activeVoiceProvider.name || ""))
                                            : qsTr("No built-in voice matches this filter.")
                                    }
                                    TextButton { visible: panel.query !== ""; size: "compact"; ghost: true; text: qsTr("Clear filter"); onClicked: panel.updateQuery("") }
                                }
                                TextButton {
                                    visible: listFooter.showMoreBtn; size: "compact"; ghost: true
                                    text: panel.allBuiltins ? qsTr("Show fewer voices") : qsTr("Show %1 more voices for this language…").arg(panel.hiddenBuiltinCount)
                                    onClicked: panel.allBuiltins = !panel.allBuiltins
                                }
                                VoiceOfflineDrawer.FlashLiteCard {
                                    Layout.fillWidth: true; visible: listFooter.showEconomy
                                    titleText: String(panel.activeVoiceProvider.economyLabel || qsTr("Lower-cost voice"))
                                    descriptionText: String(panel.activeVoiceProvider.economyDescription || "")
                                }
                            }
                        }
                    }
                }
            }

            // === 3. Fixed Footer ===
            Item {
                Layout.fillWidth: true; implicitHeight: footerPanel.implicitHeight + 24
                Rectangle { anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top; height: 1; color: Ui.tint(AppTheme.ink1, 0.06) }
                ColumnLayout {
                    id: footerPanel
                    anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top
                    anchors.topMargin: 12; anchors.leftMargin: 22; anchors.rightMargin: 22; spacing: 10

                    VoiceOfflineDrawer.StyleRow {
                        visible: panel.source === "cloud" && panel.activeVoiceProviderReady
                        Layout.fillWidth: true; styleDisabled: panel.styleDisabled; sheetWidth: sheetCard.width
                    }

                    RowLayout {
                        Layout.fillWidth: true; spacing: 12
                        Item {
                            id: studioNoteArea; Layout.fillWidth: true; Layout.minimumWidth: 0; implicitHeight: 24
                            Row {
                                anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter; spacing: 6
                                Label {
                                    id: studioNoteLabel; anchors.verticalCenter: parent.verticalCenter
                                    readonly property real maxLabelW: Math.max(48, studioNoteArea.width - studioDot.implicitWidth - studioSettingsLink.implicitWidth - 12)
                                    width: Math.min(studioNoteLabel.implicitWidth, studioNoteLabel.maxLabelW)
                                    text: panel.studioVoice ? qsTr("Studio voice active")
                                        : labsSettings.fullCast ? qsTr("Studio mode & full-cast narration")
                                        : qsTr("Studio voice servers & M4B export")
                                    color: AppTheme.ink4; font.pixelSize: 12; elide: Text.ElideRight
                                }
                                Label { id: studioDot; anchors.verticalCenter: parent.verticalCenter; text: "·"; color: AppTheme.ink4; font.pixelSize: 12 }
                                AbstractButton {
                                    id: studioSettingsLink
                                    anchors.verticalCenter: parent.verticalCenter; implicitHeight: 24; implicitWidth: studioLinkRow.implicitWidth + 10
                                    hoverEnabled: true; focusPolicy: Qt.TabFocus
                                    Accessible.role: Accessible.Button; Accessible.name: qsTr("Open Studio mode in Settings › Voices")
                                    onClicked: panel.openVoicesSettings()
                                    background: Rectangle {
                                        radius: Ui.radius(5, AppTheme.radius)
                                        color: studioSettingsLink.pressed ? AppTheme.fillPressed : studioSettingsLink.hovered ? AppTheme.fill : "transparent"
                                        Rectangle { anchors.fill: parent; anchors.margins: -2; visible: studioSettingsLink.visualFocus; radius: Ui.radius(7, AppTheme.radius); color: "transparent"; border.width: 2; border.color: AppTheme.accent }
                                    }
                                    contentItem: Row {
                                        id: studioLinkRow; anchors.centerIn: parent; spacing: 3
                                        Label { anchors.verticalCenter: parent.verticalCenter; text: qsTr("Settings › Voices"); color: studioSettingsLink.hovered ? AppTheme.accentInk : AppTheme.ink3; font.pixelSize: 12; font.weight: Font.Medium }
                                        Glyph { anchors.verticalCenter: parent.verticalCenter; width: 11; height: 11; stroke: 2.0; path: Icons.chevronRight; color: studioSettingsLink.hovered ? AppTheme.accentInk : AppTheme.ink4 }
                                    }
                                    HoverHandler { cursorShape: Qt.PointingHandCursor }
                                }
                            }
                        }
                        TextButton {
                            primary: true; enabled: !AppVoicePacks.busy || AppAi.canSpeakWith(AppNarration.voice)
                            text: AppNarration.active && AppNarration.playing ? qsTr("Done") : qsTr("Listen")
                            onClicked: panel.startOrFinishListening()
                        }
                    }
                }
            }
        }
    }
}
