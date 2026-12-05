pragma ComponentBehavior: Bound

import ClothboundCore
import QtCore
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../components"

import "../components/Format.js" as Format
import "../components/Icons.js" as Icons
import "../components/Ui.js" as Ui

// Settings › Voices (page id "listening"): default narrator, playback speed,
// delivery style, sleep timer defaults, built-in voice packs, Studio & M4B
// audiobook export, Labs full cast toggle, and cached audio management.
ColumnLayout {
    id: page

    property var toastHost: null
    property var listenSettings: null

    signal openPageRequested(string pageId)
    signal defaultSleepChanged()

    spacing: 16

    Settings {
        id: listenPrefs
        location: AppRuntime.settingsUrl
        category: "listen"
        property string voice: ""
        property string voiceName: ""
        property string defaultSleep: "off"
    }

    Settings {
        id: labsPrefs
        location: AppRuntime.settingsUrl
        category: "labs"
        property bool fullCast: false
    }

    property int packsVersion: 0
    readonly property string currentDefaultSleep: page.listenSettings ? String(page.listenSettings.defaultSleep || "off") : listenPrefs.defaultSleep

    function showToast(message) {
        if (page.toastHost)
            page.toastHost.show(message)
    }

    function prepare() {
        AppAudioCache.refreshStats()
        if (AppAi.localSpeechModel !== "")
            AppVoices.loadStudioVoices()
        if (AppAi.hasKey && AppVoices.count === 0 && !AppVoices.loading)
            AppVoices.refresh(false)
    }

    readonly property var installedPacks: page.packsVersion >= 0 && AppVoicePacks.megabytes >= 0
                                        ? AppVoicePacks.installedPacks() : []
    readonly property var downloadablePacks: page.packsVersion >= 0 ? AppVoicePacks.catalogPacks() : []
    readonly property string activeVoiceId: AppNarration.voice !== "" ? AppNarration.voice : listenPrefs.voice
    readonly property string activeVoiceName: AppNarration.voiceName !== "" ? AppNarration.voiceName : listenPrefs.voiceName

    // Ready-to-use voices for the default narrator picker (built-in installed,
    // Studio, and cloud voice suggestions when configured).
    readonly property var readyVoices: {
        void(page.packsVersion); void(AppVoices.count); void(AppVoices.studioVoices.length); void(AppAi.hasKey); void(AppAi.cloudProvider)
        const list = []
        const seen = {}
        const add = (id, name, source, subtitle) => {
            if (!id || seen[id])
                return
            seen[id] = true
            list.push({ id: id, name: name || id, source: source, subtitle: subtitle || "" })
        }
        if (AppVoicePacks.engineInstalled) {
            const installed = AppVoicePacks.searchVoices("", "", true)
            for (let i = 0; i < installed.length && i < 24; ++i)
                add(installed[i].id, installed[i].name, "local", installed[i].engine + " · " + installed[i].accent)
        }
        const studio = AppVoices.studioVoices || []
        for (let s = 0; s < studio.length; ++s)
            add(studio[s].id, studio[s].name, "local", qsTr("Studio"))
        if (AppAi.canSpeak) {
            const suggested = AppVoices.suggestions("")
            for (let g = 0; g < suggested.length && g < 16; ++g)
                add(suggested[g].id, suggested[g].title || suggested[g].name, "cloud", AppAi.providerName)
        }
        if (page.activeVoiceId !== "" && !seen[page.activeVoiceId]) {
            const isLocal = page.activeVoiceId.startsWith("builtin:") || page.activeVoiceId.startsWith("studio:")
            add(page.activeVoiceId, page.activeVoiceName || page.activeVoiceId, isLocal ? "local" : "cloud", "")
        }
        return list
    }

    readonly property var sleepOptions: [
        { value: "off",     label: qsTr("Off") },
        { value: "15",      label: qsTr("In %n minutes", "", 15) },
        { value: "30",      label: qsTr("In %n minutes", "", 30) },
        { value: "60",      label: qsTr("In %n minutes", "", 60) },
        { value: "chapter", label: qsTr("End of chapter") }
    ]

    function formatCountdown(seconds) {
        const s = Math.max(0, Math.round(seconds))
        const m = Math.floor(s / 60)
        const rem = s % 60
        return m + ":" + (rem < 10 ? "0" : "") + rem
    }

    function setDefaultSleep(value) {
        if (page.listenSettings)
            page.listenSettings.defaultSleep = value
        else
            listenPrefs.defaultSleep = value
    }

    function applyDefaultSleepNow() {
        page.defaultSleepChanged()
        const pref = page.currentDefaultSleep
        if (pref === "chapter")
            AppNarration.sleepAtEndOfChapter()
        else if (pref === "15" || pref === "30" || pref === "60")
            AppNarration.sleepIn(parseInt(pref, 10))
    }

    Connections {
        target: AppVoicePacks
        function onChanged() { page.packsVersion++ }
    }
    Connections {
        target: AppNarration
        function onVoiceChanged() {
            if (AppNarration.voice !== "") {
                listenPrefs.voice = AppNarration.voice
                listenPrefs.voiceName = AppNarration.voiceName
            }
        }
    }

    onVisibleChanged: {
        if (!page.visible && AppVoices.previewing !== "")
            AppVoices.stopPreview()
    }

    // --- 1. Playback & defaults --------------------------------------------
    SettingsCard {
        title: qsTr("Playback & defaults")
        glyph: Icons.headphones
        description: qsTr("Applied to new books automatically. Each book can still choose its own narrator in Narrator (V).")

        SettingsRow {
            title: qsTr("Default narrator")
            description: page.readyVoices.length > 0
                         ? qsTr("Used when you press P on a book that doesn't have a narrator yet.")
                         : qsTr("Download a built-in voice below or connect a speech-capable cloud provider in Intelligence to choose a narrator.")

            ProviderPill {
                visible: page.activeVoiceId !== ""
                anchors.verticalCenter: parent.verticalCenter
                where: page.activeVoiceId.startsWith("builtin:") || page.activeVoiceId.startsWith("studio:")
                       ? "local" : "cloud"
                showIcon: true
                text: page.activeVoiceId.startsWith("studio:") ? qsTr("Studio")
                    : page.activeVoiceId.startsWith("builtin:") ? qsTr("Built-in")
                    : AppAi.providerName
            }
            ComboBox {
                visible: page.readyVoices.length > 0
                width: 200
                Accessible.role: Accessible.ComboBox
                Accessible.name: qsTr("Default narrator")
                model: page.readyVoices.map(v => v.subtitle !== "" ? (v.name + " · " + v.subtitle) : v.name)
                currentIndex: Math.max(0, page.readyVoices.findIndex(v => v.id === page.activeVoiceId))
                onActivated: (index) => {
                    const picked = page.readyVoices[index]
                    if (!picked)
                        return
                    AppNarration.setVoice(picked.id, picked.name)
                    listenPrefs.voice = picked.id
                    listenPrefs.voiceName = picked.name
                }
            }
            TextButton {
                id: previewBtn
                visible: page.activeVoiceId !== "" && AppAi.canSpeakWith(page.activeVoiceId)
                size: "compact"
                readonly property bool thisPreview: AppVoices.previewing === page.activeVoiceId
                text: previewBtn.thisPreview ? qsTr("Stop") : qsTr("Preview")
                Accessible.role: Accessible.Button
                Accessible.name: previewBtn.thisPreview ? qsTr("Stop narrator preview") : qsTr("Preview default narrator")
                onClicked: {
                    if (previewBtn.thisPreview)
                        AppVoices.stopPreview()
                    else
                        AppVoices.preview(page.activeVoiceId, qsTr("This is how your books will sound when read aloud."))
                }
            }
            BusyIndicator {
                visible: AppVoices.previewing === page.activeVoiceId && AppVoices.previewBuffering
                running: visible
                anchors.verticalCenter: parent.verticalCenter
                implicitWidth: 16
                implicitHeight: 16
            }
        }

        Label {
            visible: AppVoices.problem !== ""
            Layout.fillWidth: true
            text: AppVoices.problem
            color: AppTheme.danger
            font.pixelSize: 12
            wrapMode: Text.Wrap
        }

        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: AppTheme.hairline }

        SettingsRow {
            title: qsTr("Playback speed")
            description: qsTr("%1×").arg(Number(AppNarration.rate).toLocaleString(Qt.locale(), 'f', 2))
            Slider {
                width: 200
                from: 0.75; to: 2.0; stepSize: 0.05
                Accessible.role: Accessible.Slider
                Accessible.name: qsTr("Playback speed")
                value: AppNarration.rate
                onMoved: AppNarration.rate = Math.round(value * 20) / 20
            }
        }
        Flow {
            Layout.fillWidth: true
            spacing: 6
            Repeater {
                model: [0.9, 1.0, 1.25, 1.5, 1.75]
                delegate: TextButton {
                    id: speedPreset
                    required property real modelData
                    size: "compact"
                    primary: Math.abs(AppNarration.rate - speedPreset.modelData) < 0.01
                    text: Number(speedPreset.modelData).toLocaleString(Qt.locale(), 'f', (speedPreset.modelData === 1.25 || speedPreset.modelData === 1.75) ? 2 : 1) + "×"
                    onClicked: AppNarration.rate = speedPreset.modelData
                }
            }
        }

        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: AppTheme.hairline }

        SettingsRow {
            title: qsTr("Delivery style")
            description: qsTr("How expressively style-capable cloud voices read each scene. Built-in voices always read plainly.")
            Segmented {
                model: [{ value: "plain", label: qsTr("Plain") },
                        { value: "natural", label: qsTr("Natural") },
                        { value: "dramatic", label: qsTr("Dramatic") }]
                current: AppNarration.performance
                onActivated: (value) => AppNarration.performance = value
            }
        }

        Rectangle {
            visible: AppAi.hasKey && AppAi.canSpeak
            Layout.fillWidth: true
            Layout.preferredHeight: 1
            color: AppTheme.hairline
        }
        SettingsRow {
            visible: AppAi.hasKey && AppAi.canSpeak
            title: qsTr("Lower-cost %1 voice").arg(AppAi.providerName)
            description: qsTr("Use Gemini Flash Lite for narration — about a third cheaper than standard online voices.")
            Switch {
                Accessible.role: Accessible.CheckBox
                Accessible.name: qsTr("Lower-cost voice")
                checked: AppNarration.economy
                onToggled: AppNarration.economy = checked
            }
        }

        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: AppTheme.hairline }

        SettingsRow {
            title: qsTr("Default sleep timer")
            description: AppNarration.active && (AppNarration.sleepSecondsLeft > 0 || AppNarration.sleepAtChapterEnd)
                         ? (AppNarration.sleepAtChapterEnd
                            ? qsTr("Active now: stopping at the end of this chapter.")
                            : qsTr("Active now: %1 remaining (fades out gently in the final 10 seconds).").arg(page.formatCountdown(AppNarration.sleepSecondsLeft)))
                         : qsTr("Automatically arm a sleep timer whenever you start listening.")
            ComboBox {
                width: 170
                Accessible.role: Accessible.ComboBox
                Accessible.name: qsTr("Default sleep timer")
                model: page.sleepOptions.map(o => o.label)
                currentIndex: Math.max(0, page.sleepOptions.findIndex(o => o.value === page.currentDefaultSleep))
                onActivated: (index) => {
                    const picked = page.sleepOptions[index].value
                    page.setDefaultSleep(picked)
                    if (AppNarration.active) {
                        if (picked === "off")
                            AppNarration.sleepIn(0)
                        else
                            page.applyDefaultSleepNow()
                    }
                }
            }
            TextButton {
                visible: AppNarration.active && (AppNarration.sleepSecondsLeft > 0 || AppNarration.sleepAtChapterEnd)
                size: "compact"
                ghost: true
                text: qsTr("Stop timer")
                onClicked: AppNarration.sleepIn(0)
            }
        }
    }

    // --- 2. Built-in voices (Sherpa-ONNX / Kokoro / Pocket / Piper) --------
    SettingsCard {
        visible: AppVoicePacks.supported
        title: qsTr("Built-in voices")
        glyph: Icons.computer
        glyphColor: AppTheme.positive
        description: qsTr("Run privately on this computer without an API key or internet connection.")
        headerExtra: Badge {
            showDot: true
            where: AppVoicePacks.engineInstalled ? "local" : "none"
            text: AppVoicePacks.engineInstalled
                  ? qsTr("Sherpa-ONNX %1").arg(AppVoicePacks.engineVersion)
                  : qsTr("Not installed")
        }

        Label {
            visible: AppVoicePacks.engineInstalled
            Layout.fillWidth: true
            text: {
                const parts = [
                    qsTr("%1 voices ready").arg(AppVoicePacks.installedVoiceCount),
                    qsTr("%1 CPU threads").arg(AppLocalSpeech.threads),
                    Format.size(AppVoicePacks.megabytes * 1024 * 1024, Qt.locale())
                ]
                if (AppLocalSpeech.averageSpeed > 0)
                    parts.push(qsTr("%1× real time").arg(Number(AppLocalSpeech.averageSpeed).toLocaleString(Qt.locale(), 'f', 1)))
                return parts.join(" · ")
            }
            color: AppTheme.ink3
            font.pixelSize: 12
            font.features: ({ "tnum": 1 })
            wrapMode: Text.Wrap
        }

        Rectangle {
            visible: AppVoicePacks.busy
            Layout.fillWidth: true
            implicitHeight: dlCol.implicitHeight + 20
            radius: Ui.radius(8, AppTheme.radius)
            color: AppTheme.accentSoft
            border.width: 1
            border.color: Ui.tint(AppTheme.accent, 0.25)

            ColumnLayout {
                id: dlCol
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: 10
                spacing: 6

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    BusyIndicator { running: AppVoicePacks.busy; implicitWidth: 14; implicitHeight: 14 }
                    Label {
                        Layout.fillWidth: true
                        text: AppVoicePacks.installing !== ""
                              ? qsTr("Downloading %1… %2%").arg(AppVoicePacks.installing).arg(Math.round(AppVoicePacks.progress * 100))
                              : qsTr("Installing voice pack…")
                        color: AppTheme.ink1
                        font.pixelSize: 12
                        font.weight: Font.Medium
                        elide: Text.ElideRight
                    }
                    TextButton { size: "compact"; text: qsTr("Cancel"); onClicked: AppVoicePacks.cancel() }
                }
                ProgressBar { Layout.fillWidth: true; value: AppVoicePacks.progress }
            }
        }

        Label {
            visible: AppVoicePacks.problem !== ""
            Layout.fillWidth: true
            text: AppVoicePacks.problem
            color: AppTheme.danger
            font.pixelSize: 12
            wrapMode: Text.Wrap
        }

        Repeater {
            model: page.installedPacks
            delegate: ColumnLayout {
                id: packEntry
                required property var modelData
                required property int index
                property bool confirming: false

                Timer {
                    running: packEntry.confirming
                    interval: 4000
                    onTriggered: packEntry.confirming = false
                }

                Layout.fillWidth: true
                spacing: 8

                Rectangle {
                    visible: packEntry.index > 0
                    Layout.fillWidth: true
                    Layout.preferredHeight: 1
                    color: AppTheme.hairline
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 12

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 1
                        Label {
                            Layout.fillWidth: true
                            text: packEntry.modelData.title
                            color: AppTheme.ink1
                            font.pixelSize: 13
                            font.weight: Font.Medium
                            elide: Text.ElideRight
                        }
                        Label {
                            Layout.fillWidth: true
                            text: {
                                const parts = []
                                if (packEntry.modelData.voiceCount > 0)
                                    parts.push(qsTr("%1 voices").arg(packEntry.modelData.voiceCount))
                                if (packEntry.modelData.license)
                                    parts.push(packEntry.modelData.license)
                                return parts.join(" · ")
                            }
                            visible: text !== ""
                            color: AppTheme.ink4
                            font.pixelSize: 11
                            elide: Text.ElideRight
                        }
                    }

                    Label {
                        text: Format.size((packEntry.modelData.megabytes || 0) * 1024 * 1024, Qt.locale())
                        color: AppTheme.ink3
                        font.pixelSize: 12
                        font.features: ({ "tnum": 1 })
                    }

                    TextButton {
                        size: "compact"
                        enabled: !AppVoicePacks.busy
                        text: packEntry.confirming ? qsTr("Remove?") : qsTr("Remove")
                        Accessible.role: Accessible.Button
                        Accessible.name: packEntry.confirming ? qsTr("Confirm remove %1").arg(packEntry.modelData.title) : qsTr("Remove %1").arg(packEntry.modelData.title)
                        onClicked: {
                            if (!packEntry.confirming) {
                                packEntry.confirming = true
                                return
                            }
                            packEntry.confirming = false
                            if (AppVoices.previewing !== "")
                                AppVoices.stopPreview()
                            if (AppNarration.active && AppNarration.voice.startsWith("builtin:"))
                                AppNarration.stop()
                            const removedTitle = packEntry.modelData.title
                            AppVoicePacks.remove(packEntry.modelData.id)
                            page.showToast(qsTr("Removed %1").arg(removedTitle))
                        }
                    }
                }
            }
        }

        ColumnLayout {
            id: catalogWrap
            readonly property var pendingPacks: page.downloadablePacks.filter(p => !p.installed)
            visible: catalogWrap.pendingPacks.length > 0
            Layout.fillWidth: true
            spacing: 8

            Rectangle {
                visible: page.installedPacks.length > 0
                Layout.fillWidth: true
                Layout.preferredHeight: 1
                color: AppTheme.hairline
            }

            Repeater {
                model: catalogWrap.pendingPacks
                delegate: ColumnLayout {
                    id: catalogEntry
                    required property var modelData
                    required property int index
                    Layout.fillWidth: true
                    spacing: 8

                    Rectangle {
                        visible: catalogEntry.index > 0
                        Layout.fillWidth: true
                        Layout.preferredHeight: 1
                        color: AppTheme.hairline
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 12

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 1
                            Label {
                                Layout.fillWidth: true
                                text: catalogEntry.modelData.title
                                color: AppTheme.ink1
                                font.pixelSize: 13
                                font.weight: Font.Medium
                                elide: Text.ElideRight
                            }
                            Label {
                                Layout.fillWidth: true
                                text: qsTr("%1 voices · %2 download")
                                      .arg(catalogEntry.modelData.voiceCount)
                                      .arg(Format.size(catalogEntry.modelData.bytes, Qt.locale()))
                                color: AppTheme.ink3
                                font.pixelSize: 11
                                elide: Text.ElideRight
                            }
                        }

                        TextButton {
                            size: "compact"
                            primary: page.installedPacks.length === 0 && catalogEntry.modelData.kind === "kokoro"
                            glyph: Icons.download
                            enabled: !AppVoicePacks.busy
                            text: qsTr("Download")
                            Accessible.role: Accessible.Button
                            Accessible.name: qsTr("Download %1").arg(catalogEntry.modelData.title)
                            onClicked: AppVoicePacks.installPack(catalogEntry.modelData.id)
                        }
                    }
                }
            }
        }

        Label {
            Layout.fillWidth: true
            text: qsTr("Individual Piper voices for 40+ more languages can be downloaded on demand in Narrator (V) while reading.")
            color: AppTheme.ink4
            font.pixelSize: 11
            wrapMode: Text.Wrap
            lineHeight: 1.35
        }
    }

    // --- 3. Studio, Offline Pre-Download & Audiobook export ----------------
    SettingsCard {
        title: qsTr("Studio & audiobooks")
        glyph: Icons.disc
        description: qsTr("Pre-download chapters for offline listening and export chaptered M4B audiobooks from the Narrator panel (V) while reading, or from any book's Details drawer.")

        SettingsRow {
            id: studioRow
            readonly property bool studioConnected: AppAi.localSpeechModel !== ""
            title: qsTr("Studio voice server")
            description: studioRow.studioConnected
                         ? qsTr("Connected to %1 (%2) · %3 Studio voices available.")
                               .arg(AppAi.localName).arg(AppAi.localSpeechModel).arg(AppVoices.studioVoices.length)
                         : qsTr("Connect an OpenAI-compatible local speech server in Settings › Intelligence for Studio voices.")
            TextButton {
                visible: AppAi.localSpeechModel !== ""
                size: "compact"
                text: qsTr("Refresh")
                onClicked: {
                    AppVoices.loadStudioVoices()
                    page.showToast(qsTr("Refreshed Studio voices"))
                }
            }
            TextButton {
                size: "compact"
                ghost: AppAi.localSpeechModel !== ""
                text: AppAi.localSpeechModel !== "" ? qsTr("Configure…") : qsTr("Set up…")
                onClicked: page.openPageRequested("intelligence")
            }
        }

        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: AppTheme.hairline }

        SettingsRow {
            title: qsTr("Audiobook export folder")
            description: {
                const folder = AppAudioCache.audiobookFolder.replace(/^\/home\/[^/]+/, "~")
                if (!AppAudioCache.ffmpegAvailable)
                    return qsTr("%1 · ffmpeg not found on PATH (install ffmpeg to save M4B audiobooks).").arg(folder)
                return qsTr("Saved M4B files with chapter markers go to %1 · ffmpeg ready.").arg(folder)
            }
            Badge {
                anchors.verticalCenter: parent.verticalCenter
                showDot: true
                where: AppAudioCache.ffmpegAvailable ? "local" : "cloud"
                text: AppAudioCache.ffmpegAvailable ? qsTr("ffmpeg ready") : qsTr("ffmpeg missing")
            }
            TextButton {
                size: "compact"
                text: qsTr("Open folder")
                Accessible.role: Accessible.Button
                Accessible.name: qsTr("Open audiobook export folder")
                onClicked: AppAudioCache.openAudiobookFolder()
            }
        }

        ColumnLayout {
            visible: AppAudiobook.busy
            Layout.fillWidth: true
            spacing: 6
            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                BusyIndicator { running: AppAudiobook.busy; implicitWidth: 14; implicitHeight: 14 }
                Label {
                    Layout.fillWidth: true
                    text: qsTr("Exporting M4B audiobook… %1%").arg(Math.round(AppAudiobook.progress * 100))
                    color: AppTheme.ink2
                    font.pixelSize: 12
                }
                TextButton { size: "compact"; text: qsTr("Cancel"); onClicked: AppAudiobook.cancel() }
            }
            ProgressBar { Layout.fillWidth: true; value: AppAudiobook.progress }
        }

        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: AppTheme.hairline }

        SettingsRow {
            title: qsTr("Full cast narration (Labs)")
            description: qsTr("Opt-in: assign distinct voices to characters in Narrator (V). Off by default.")
            Switch {
                Accessible.role: Accessible.CheckBox
                Accessible.name: qsTr("Enable full cast narration")
                checked: labsPrefs.fullCast
                onToggled: labsPrefs.fullCast = checked
            }
        }
    }

    // --- 4. Audio cache ----------------------------------------------------
    SettingsCard {
        id: cacheCard
        title: qsTr("Audio kept for listening again")
        glyph: Icons.tray
        description: qsTr("Narration is cached on disk so chapters heard once replay instantly and cost nothing the second time.")

        property bool confirmingClear: false
        readonly property bool hasCachedAudio: AppAudioCache.clipCount > 0 || AppAudioCache.megabytes > 0

        Timer {
            running: cacheCard.confirmingClear
            interval: 4000
            onTriggered: cacheCard.confirmingClear = false
        }

        SettingsRow {
            title: AppAudioCache.clearing
                   ? qsTr("Clearing audio cache…")
                   : cacheCard.hasCachedAudio
                   ? qsTr("%1 kept on disk (%2 clips)")
                         .arg(Format.size(AppAudioCache.megabytes * 1024 * 1024, Qt.locale()))
                         .arg(AppAudioCache.clipCount.toLocaleString(Qt.locale(), 'f', 0))
                   : qsTr("No audio kept")
            description: cacheCard.hasCachedAudio
                         ? qsTr("Clearing removes cached clips; saved M4B audiobooks in %1 stay untouched.")
                               .arg(AppAudioCache.audiobookFolder.replace(/^\/home\/[^/]+/, "~"))
                         : ""
            BusyIndicator {
                visible: AppAudioCache.clearing
                running: visible
                anchors.verticalCenter: parent.verticalCenter
                implicitWidth: 16
                implicitHeight: 16
            }
            TextButton {
                size: "compact"
                enabled: cacheCard.hasCachedAudio && !AppAudioCache.clearing
                text: cacheCard.confirmingClear ? qsTr("Clear cache?") : qsTr("Clear")
                Accessible.role: Accessible.Button
                Accessible.name: cacheCard.confirmingClear ? qsTr("Confirm clear audio cache") : qsTr("Clear audio cache")
                onClicked: {
                    if (!cacheCard.confirmingClear) {
                        cacheCard.confirmingClear = true
                        return
                    }
                    cacheCard.confirmingClear = false
                    AppAudioCache.clear()
                    page.showToast(qsTr("Audio cache cleared"))
                }
            }
        }
    }
}
