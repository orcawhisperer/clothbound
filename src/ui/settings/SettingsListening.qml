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
// delivery style, sleep timer defaults, cloud voice providers & ElevenLabs key/model,
// built-in voice packs, Studio & M4B audiobook export, Labs full cast, and audio cache.
ColumnLayout {
    id: page

    property var toastHost: null
    property var listenSettings: null
    property int packsVersion: 0
    property bool replacingVoiceKey: false
    property bool showVoiceKey: false
    property bool confirmingRemoveVoiceKey: false

    signal openPageRequested(string pageId)
    signal defaultSleepChanged()

    spacing: 16

    Settings { id: listenPrefs; location: AppRuntime.settingsUrl; category: "listen"; property string voice: ""; property string voiceName: ""; property string defaultSleep: "off" }
    Settings { id: labsPrefs; location: AppRuntime.settingsUrl; category: "labs"; property bool fullCast: false }
    Timer { running: page.confirmingRemoveVoiceKey; interval: 4000; onTriggered: page.confirmingRemoveVoiceKey = false }

    readonly property string currentDefaultSleep: page.listenSettings ? String(page.listenSettings.defaultSleep || "off") : listenPrefs.defaultSleep
    readonly property var activeVoiceProvider: {
        const list = AppAi.cloudVoiceProviders || []
        const cur = AppAi.cloudVoiceProvider
        for (let i = 0; i < list.length; ++i)
            if (list[i].id === cur) return list[i]
        return list.length > 0 ? list[0] : ({
            id: cur || "gemini", name: "Gemini", hasKey: false, checking: false, connected: false,
            verified: false, checkFailed: false, status: "", maskedKey: "", fromEnvironment: false,
            consoleUrl: "", envVar: "", speechModel: "", supportsDesigner: false, supportsEconomy: false,
            economyLabel: "", economyDescription: "", privacyNote: ""
        })
    }
    readonly property var elevenLabsProvider: {
        const list = AppAi.cloudVoiceProviders || []
        for (let i = 0; i < list.length; ++i)
            if (list[i].id === "elevenlabs") return list[i]
        return null
    }
    readonly property bool askingForVoiceKey: !page.activeVoiceProvider.hasKey || page.replacingVoiceKey
    readonly property bool showEconomyRow: !!page.activeVoiceProvider.hasKey && !!page.activeVoiceProvider.supportsEconomy

    function showToast(message) { if (page.toastHost) page.toastHost.show(message) }
    function hostLabel(url) { return String(url || "").replace(/^https?:\/\//, "") }
    function cancelVoiceKeyEdit() {
        page.replacingVoiceKey = false; page.showVoiceKey = false; page.confirmingRemoveVoiceKey = false
        voiceKeyInput.text = ""
    }
    function saveVoiceKey() {
        const id = String(page.activeVoiceProvider.id || AppAi.cloudVoiceProvider || "")
        if (id !== "" && voiceKeyInput.text.trim() !== "")
            AppAi.setKeyFor(id, voiceKeyInput.text)
    }
    function voiceProviderLabel(voiceId) {
        const id = String(voiceId || "").trim()
        if (id.startsWith("studio:")) return qsTr("Studio")
        if (id.startsWith("builtin:")) return qsTr("Built-in")
        if (id.startsWith("openai:")) return "OpenAI"
        if (id.startsWith("elevenlabs:")) return "ElevenLabs"
        const bare = id.toLowerCase()
        const oai = ["marin", "cedar", "alloy", "ash", "ballad", "coral", "echo", "fable", "nova", "onyx", "sage", "shimmer", "verse"]
        return oai.indexOf(bare) >= 0 ? "OpenAI" : "Gemini"
    }

    function prepare() {
        AppAudioCache.refreshStats()
        page.cancelVoiceKeyEdit()
        if (AppAi.localSpeechModel !== "") AppVoices.loadStudioVoices()
        if (AppAi.canSpeakWithProvider(AppAi.cloudVoiceProvider) && AppVoices.count === 0 && !AppVoices.loading)
            AppVoices.refresh(false, AppAi.cloudVoiceProvider)
    }

    readonly property var installedPacks: page.packsVersion >= 0 && AppVoicePacks.megabytes >= 0
                                        ? AppVoicePacks.installedPacks() : []
    readonly property var downloadablePacks: page.packsVersion >= 0 ? AppVoicePacks.catalogPacks() : []
    readonly property string activeVoiceId: AppNarration.voice !== "" ? AppNarration.voice : listenPrefs.voice
    readonly property string activeVoiceName: AppNarration.voiceName !== "" ? AppNarration.voiceName : listenPrefs.voiceName

    // Ready-to-use voices for the default narrator picker (built-in installed,
    // Studio, and cloud voice suggestions when configured).
    readonly property var readyVoices: {
        void(page.packsVersion); void(AppVoices.count); void(AppVoices.studioVoices.length)
        void(AppAi.hasAnyCloudSpeechKey); void(AppAi.cloudVoiceProvider); void(AppAi.cloudVoiceProviders)
        const list = []
        const seen = {}
        const add = (id, name, source, subtitle) => {
            if (!id || seen[id]) return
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
        if (AppAi.canSpeakWithProvider(AppAi.cloudVoiceProvider)) {
            const suggested = AppVoices.suggestions("")
            for (let g = 0; g < suggested.length && g < 16; ++g)
                add(suggested[g].id, suggested[g].title || suggested[g].name, "cloud",
                    String(suggested[g].providerName || page.activeVoiceProvider.name || ""))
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

    Connections { target: AppVoicePacks; function onChanged() { page.packsVersion++ } }
    Connections {
        target: AppNarration
        function onVoiceChanged() {
            if (AppNarration.voice !== "") { listenPrefs.voice = AppNarration.voice; listenPrefs.voiceName = AppNarration.voiceName }
        }
    }
    Connections {
        target: AppAi
        function onKeyChecked(ok, message) {
            void(message)
            if (ok) {
                page.cancelVoiceKeyEdit()
                if (AppAi.canSpeakWithProvider(AppAi.cloudVoiceProvider))
                    AppVoices.refresh(false, AppAi.cloudVoiceProvider)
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
                         : qsTr("Download a built-in voice or connect a cloud voice provider below to choose a narrator.")

            ProviderPill {
                visible: page.activeVoiceId !== ""
                anchors.verticalCenter: parent.verticalCenter
                where: page.activeVoiceId.startsWith("builtin:") || page.activeVoiceId.startsWith("studio:") ? "local" : "cloud"
                showIcon: true
                text: page.voiceProviderLabel(page.activeVoiceId)
            }
            ComboBox {
                visible: page.readyVoices.length > 0; width: 200
                Accessible.role: Accessible.ComboBox; Accessible.name: qsTr("Default narrator")
                model: page.readyVoices.map(v => v.subtitle !== "" ? (v.name + " · " + v.subtitle) : v.name)
                currentIndex: Math.max(0, page.readyVoices.findIndex(v => v.id === page.activeVoiceId))
                onActivated: (index) => {
                    const picked = page.readyVoices[index]
                    if (!picked) return
                    AppNarration.setVoice(picked.id, picked.name)
                    listenPrefs.voice = picked.id; listenPrefs.voiceName = picked.name
                }
            }
            TextButton {
                id: previewBtn
                visible: page.activeVoiceId !== "" && AppAi.canSpeakWith(page.activeVoiceId); size: "compact"
                readonly property bool thisPreview: AppVoices.previewing === page.activeVoiceId
                text: previewBtn.thisPreview ? qsTr("Stop") : qsTr("Preview")
                Accessible.role: Accessible.Button
                Accessible.name: previewBtn.thisPreview ? qsTr("Stop narrator preview") : qsTr("Preview default narrator")
                onClicked: {
                    if (previewBtn.thisPreview) AppVoices.stopPreview()
                    else AppVoices.preview(page.activeVoiceId, qsTr("This is how your books will sound when read aloud."))
                }
            }
            BusyIndicator {
                id: previewBusy
                visible: AppVoices.previewing === page.activeVoiceId && AppVoices.previewBuffering
                running: previewBusy.visible; anchors.verticalCenter: parent.verticalCenter; implicitWidth: 16; implicitHeight: 16
            }
        }

        Label { visible: AppVoices.problem !== ""; Layout.fillWidth: true; text: AppVoices.problem; color: AppTheme.danger; font.pixelSize: 12; wrapMode: Text.Wrap }
        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: AppTheme.hairline }

        SettingsRow {
            title: qsTr("Playback speed")
            description: qsTr("%1×").arg(Number(AppNarration.rate).toLocaleString(Qt.locale(), 'f', 2))
            Slider {
                id: speedSlider
                width: 200; from: 0.75; to: 2.0; stepSize: 0.05
                Accessible.role: Accessible.Slider; Accessible.name: qsTr("Playback speed")
                value: AppNarration.rate
                onMoved: AppNarration.rate = Math.round(speedSlider.value * 20) / 20
            }
        }
        Flow {
            Layout.fillWidth: true; spacing: 6
            Repeater {
                model: [0.9, 1.0, 1.25, 1.5, 1.75]
                delegate: TextButton {
                    id: speedPreset
                    required property real modelData
                    size: "compact"; primary: Math.abs(AppNarration.rate - speedPreset.modelData) < 0.01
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
                model: [{ value: "plain", label: qsTr("Plain") }, { value: "natural", label: qsTr("Natural") }, { value: "dramatic", label: qsTr("Dramatic") }]
                current: AppNarration.performance
                onActivated: (value) => AppNarration.performance = String(value)
            }
        }

        Rectangle { visible: page.showEconomyRow; Layout.fillWidth: true; Layout.preferredHeight: 1; color: AppTheme.hairline }
        SettingsRow {
            visible: page.showEconomyRow
            title: String(page.activeVoiceProvider.economyLabel || qsTr("Lower-cost %1 voice").arg(String(page.activeVoiceProvider.name || "")))
            description: String(page.activeVoiceProvider.economyDescription || "")
            Switch {
                id: economySwitch
                Accessible.role: Accessible.CheckBox; Accessible.name: String(page.activeVoiceProvider.economyLabel || qsTr("Lower-cost voice"))
                checked: AppNarration.economy
                onToggled: AppNarration.economy = economySwitch.checked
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

    // --- 2. Cloud voices (OpenAI, ElevenLabs, Gemini) ----------------------
    SettingsCard {
        id: cloudVoicesCard
        visible: AppAi.cloudVoiceProviders.length > 0
        title: qsTr("Cloud voices")
        glyph: Icons.cloud
        glyphColor: AppTheme.cloudInk
        description: qsTr("Connect OpenAI, ElevenLabs, or Gemini with your own API key. Cloud voices work independently from your Text AI provider.")
        headerExtra: Row {
            spacing: 6
            BusyIndicator { visible: !!page.activeVoiceProvider.checking; running: !!page.activeVoiceProvider.checking; anchors.verticalCenter: parent.verticalCenter; implicitWidth: 14; implicitHeight: 14 }
            Rectangle {
                anchors.verticalCenter: parent.verticalCenter; width: 7; height: 7; radius: 3.5
                color: page.activeVoiceProvider.checking ? AppTheme.cloud : page.activeVoiceProvider.verified ? AppTheme.positive
                     : page.activeVoiceProvider.checkFailed ? AppTheme.danger : page.activeVoiceProvider.hasKey ? AppTheme.cloud : AppTheme.ink4
            }
            Label {
                anchors.verticalCenter: parent.verticalCenter; font.pixelSize: 12
                color: page.activeVoiceProvider.checkFailed ? AppTheme.danger : AppTheme.ink3
                text: page.activeVoiceProvider.checking ? qsTr("Checking…")
                    : page.activeVoiceProvider.verified ? qsTr("Connected")
                    : page.activeVoiceProvider.checkFailed ? qsTr("Connection failed")
                    : page.activeVoiceProvider.hasKey ? qsTr("Key saved") : qsTr("Not connected")
            }
        }

        Flow {
            Layout.fillWidth: true; spacing: 6
            Repeater {
                model: AppAi.cloudVoiceProviders
                delegate: AbstractButton {
                    id: vpBtn
                    required property var modelData
                    readonly property bool selected: AppAi.cloudVoiceProvider === String(vpBtn.modelData.id || "")
                    hoverEnabled: true; focusPolicy: Qt.TabFocus
                    implicitWidth: vpRow.implicitWidth + 18; implicitHeight: 28
                    Accessible.role: Accessible.RadioButton; Accessible.checked: vpBtn.selected
                    Accessible.name: String(vpBtn.modelData.name || vpBtn.modelData.id || "")
                    HoverHandler { cursorShape: Qt.PointingHandCursor }
                    onClicked: {
                        const target = String(vpBtn.modelData.id || "")
                        if (target !== "" && !vpBtn.selected) {
                            page.cancelVoiceKeyEdit()
                            AppAi.cloudVoiceProvider = target
                            if (AppAi.canSpeakWithProvider(target)) AppVoices.refresh(false, target)
                        }
                    }
                    background: Rectangle {
                        radius: Ui.radius(6, AppTheme.radius)
                        color: vpBtn.selected ? AppTheme.accentSoft : vpBtn.hovered ? Ui.tint(AppTheme.ink1, 0.07) : Ui.tint(AppTheme.ink1, 0.04)
                        border.width: 1; border.color: vpBtn.selected ? Ui.tint(AppTheme.accent, 0.55) : Ui.tint(AppTheme.ink1, 0.08)
                        Behavior on color { enabled: !AppTheme.reducedMotion; ColorAnimation { duration: 100 } }
                        Rectangle { anchors.fill: parent; anchors.margins: -2; visible: vpBtn.visualFocus; radius: Ui.radius(8, AppTheme.radius); color: "transparent"; border.width: 2; border.color: AppTheme.accent }
                    }
                    contentItem: Item {
                        Row {
                            id: vpRow; anchors.centerIn: parent; spacing: 5
                            Rectangle { visible: !!vpBtn.modelData.hasKey; anchors.verticalCenter: parent.verticalCenter; width: 6; height: 6; radius: 3; color: vpBtn.modelData.verified ? AppTheme.positive : AppTheme.cloud }
                            Label { anchors.verticalCenter: parent.verticalCenter; text: String(vpBtn.modelData.name || vpBtn.modelData.id || ""); color: vpBtn.selected ? AppTheme.accentInk : AppTheme.ink2; font.pixelSize: 12; font.weight: vpBtn.selected ? Font.DemiBold : Font.Normal }
                        }
                    }
                }
            }
        }

        Label {
            Layout.fillWidth: true; color: AppTheme.ink3; font.pixelSize: 12; wrapMode: Text.Wrap; lineHeight: 1.35
            text: !page.activeVoiceProvider.hasKey
                  ? qsTr("Add your own %1 API key. Kept in the system keyring, never in a file.").arg(String(page.activeVoiceProvider.name || ""))
                  : page.activeVoiceProvider.fromEnvironment
                    ? qsTr("Your %1 key is set via %2.").arg(String(page.activeVoiceProvider.name || "")).arg(String(page.activeVoiceProvider.envVar || "env"))
                    : qsTr("Your %1 key is stored in the system keyring, never in a file.").arg(String(page.activeVoiceProvider.name || ""))
        }

        RowLayout {
            Layout.fillWidth: true; spacing: 8
            visible: !!page.activeVoiceProvider.hasKey && !page.replacingVoiceKey && String(page.activeVoiceProvider.maskedKey || "") !== ""
            Label { Layout.fillWidth: true; text: String(page.activeVoiceProvider.maskedKey || ""); color: AppTheme.ink2; font.pixelSize: 12; font.features: ({ "tnum": 1 }); elide: Text.ElideMiddle }
            TextButton {
                size: "compact"; ghost: true; enabled: !page.activeVoiceProvider.checking; text: qsTr("Test")
                Accessible.role: Accessible.Button; Accessible.name: qsTr("Test %1 connection").arg(String(page.activeVoiceProvider.name || ""))
                onClicked: AppAi.checkFor(String(page.activeVoiceProvider.id || AppAi.cloudVoiceProvider))
            }
            TextButton {
                size: "compact"; visible: !page.activeVoiceProvider.fromEnvironment; text: qsTr("Change key")
                Accessible.role: Accessible.Button; Accessible.name: qsTr("Change %1 API key").arg(String(page.activeVoiceProvider.name || ""))
                onClicked: { page.replacingVoiceKey = true; voiceKeyInput.forceActiveFocus() }
            }
        }

        ColumnLayout {
            Layout.fillWidth: true; visible: page.askingForVoiceKey; spacing: 8
            RowLayout {
                Layout.fillWidth: true; spacing: 6
                TextField {
                    id: voiceKeyInput; Layout.fillWidth: true
                    echoMode: page.showVoiceKey ? TextInput.Normal : TextInput.Password
                    placeholderText: qsTr("Paste your %1 API key").arg(String(page.activeVoiceProvider.name || ""))
                    Accessible.role: Accessible.EditableText; Accessible.name: qsTr("%1 API key").arg(String(page.activeVoiceProvider.name || ""))
                    Keys.onReturnPressed: page.saveVoiceKey(); Keys.onEnterPressed: page.saveVoiceKey()
                    Keys.onEscapePressed: (event) => { if (page.replacingVoiceKey) { page.cancelVoiceKeyEdit(); event.accepted = true } }
                }
                TextButton {
                    size: "compact"; ghost: true; text: page.showVoiceKey ? qsTr("Hide") : qsTr("Show")
                    Accessible.role: Accessible.Button; Accessible.name: page.showVoiceKey ? qsTr("Hide API key") : qsTr("Show API key")
                    onClicked: page.showVoiceKey = !page.showVoiceKey
                }
                TextButton {
                    size: "compact"; primary: true; text: qsTr("Save")
                    enabled: voiceKeyInput.text.trim() !== "" && !page.activeVoiceProvider.checking
                    Accessible.role: Accessible.Button; Accessible.name: qsTr("Save %1 API key").arg(String(page.activeVoiceProvider.name || ""))
                    onClicked: page.saveVoiceKey()
                }
                TextButton {
                    size: "compact"; visible: page.replacingVoiceKey; text: qsTr("Cancel")
                    Accessible.role: Accessible.Button; Accessible.name: qsTr("Cancel key change")
                    onClicked: page.cancelVoiceKeyEdit()
                }
            }
            RowLayout {
                Layout.fillWidth: true; spacing: 8
                Label {
                    id: voiceConsoleLink; Layout.fillWidth: true
                    visible: String(page.activeVoiceProvider.consoleUrl || "") !== ""
                    textFormat: Text.StyledText
                    text: qsTr("Get a key at <a href=\"%1\">%2</a> (or set %3).").arg(String(page.activeVoiceProvider.consoleUrl || "")).arg(page.hostLabel(page.activeVoiceProvider.consoleUrl)).arg(String(page.activeVoiceProvider.envVar || ""))
                    color: AppTheme.ink4; linkColor: AppTheme.accentInk; font.pixelSize: 11; wrapMode: Text.Wrap
                    onLinkActivated: (link) => Qt.openUrlExternally(link)
                    HoverHandler { cursorShape: voiceConsoleLink.hoveredLink ? Qt.PointingHandCursor : Qt.ArrowCursor }
                }
                TextButton {
                    size: "compact"; ghost: true
                    visible: page.replacingVoiceKey && !!page.activeVoiceProvider.hasKey && !page.activeVoiceProvider.fromEnvironment
                    text: page.confirmingRemoveVoiceKey ? qsTr("Remove key?") : qsTr("Remove")
                    Accessible.role: Accessible.Button; Accessible.name: qsTr("Remove %1 API key").arg(String(page.activeVoiceProvider.name || ""))
                    onClicked: {
                        if (!page.confirmingRemoveVoiceKey) { page.confirmingRemoveVoiceKey = true; return }
                        const id = String(page.activeVoiceProvider.id || AppAi.cloudVoiceProvider)
                        const removed = String(page.activeVoiceProvider.name || id)
                        page.cancelVoiceKeyEdit(); AppAi.forgetKeyFor(id)
                        page.showToast(qsTr("%1 API key removed").arg(removed))
                    }
                }
            }
        }

        Label {
            id: voiceErrLabel
            Layout.fillWidth: true
            readonly property string provStatus: String(page.activeVoiceProvider.status || "")
            visible: voiceErrLabel.provStatus !== "" && !page.activeVoiceProvider.checking && (!!page.activeVoiceProvider.checkFailed || (!page.activeVoiceProvider.connected && voiceErrLabel.provStatus !== qsTr("No key yet") && voiceErrLabel.provStatus !== qsTr("Ready")))
            text: voiceErrLabel.provStatus; color: AppTheme.danger; font.pixelSize: 11; wrapMode: Text.Wrap; lineHeight: 1.35
        }

        RowLayout {
            visible: String(page.activeVoiceProvider.id || "") !== "elevenlabs"
            Layout.fillWidth: true; spacing: 8
            Label { Layout.fillWidth: true; text: qsTr("%1 keys are shared with Cloud Text AI in Settings › Intelligence.").arg(String(page.activeVoiceProvider.name || "")); color: AppTheme.ink4; font.pixelSize: 11; wrapMode: Text.Wrap }
            TextButton { size: "compact"; ghost: true; text: qsTr("Intelligence…"); Accessible.role: Accessible.Button; Accessible.name: qsTr("Open Intelligence settings"); onClicked: page.openPageRequested("intelligence") }
        }

        Rectangle { visible: !!(page.elevenLabsProvider && page.elevenLabsProvider.hasKey); Layout.fillWidth: true; Layout.preferredHeight: 1; color: AppTheme.hairline }
        SettingsRow {
            visible: !!(page.elevenLabsProvider && page.elevenLabsProvider.hasKey)
            title: qsTr("ElevenLabs model")
            description: AppAi.elevenLabsModel === "eleven_v3"
                         ? qsTr("Eleven v3: expressive narration with richer emotional cues.")
                         : qsTr("Multilingual v2: steady, natural narration across 29 languages.")
            Segmented {
                compact: true
                model: [{ value: "eleven_multilingual_v2", label: qsTr("Multilingual v2") }, { value: "eleven_v3", label: qsTr("Eleven v3") }]
                current: AppAi.elevenLabsModel
                onActivated: (value) => AppAi.elevenLabsModel = String(value)
            }
        }
    }

    // --- 3. Built-in voices (Sherpa-ONNX / Kokoro / Pocket / Piper) --------
    SettingsCard {
        visible: AppVoicePacks.supported
        title: qsTr("Built-in voices"); glyph: Icons.computer; glyphColor: AppTheme.positive
        description: qsTr("Run privately on this computer without an API key or internet connection.")
        headerExtra: Badge {
            showDot: true; where: AppVoicePacks.engineInstalled ? "local" : "none"
            text: AppVoicePacks.engineInstalled ? qsTr("Sherpa-ONNX %1").arg(AppVoicePacks.engineVersion) : qsTr("Not installed")
        }

        Label {
            visible: AppVoicePacks.engineInstalled; Layout.fillWidth: true
            text: {
                const parts = [qsTr("%1 voices ready").arg(AppVoicePacks.installedVoiceCount), qsTr("%1 CPU threads").arg(AppLocalSpeech.threads), Format.size(AppVoicePacks.megabytes * 1024 * 1024, Qt.locale())]
                if (AppLocalSpeech.averageSpeed > 0) parts.push(qsTr("%1× real time").arg(Number(AppLocalSpeech.averageSpeed).toLocaleString(Qt.locale(), 'f', 1)))
                return parts.join(" · ")
            }
            color: AppTheme.ink3; font.pixelSize: 12; font.features: ({ "tnum": 1 }); wrapMode: Text.Wrap
        }

        Rectangle {
            visible: AppVoicePacks.busy; Layout.fillWidth: true; implicitHeight: dlCol.implicitHeight + 20
            radius: Ui.radius(8, AppTheme.radius); color: AppTheme.accentSoft; border.width: 1; border.color: Ui.tint(AppTheme.accent, 0.25)
            ColumnLayout {
                id: dlCol; anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top; anchors.margins: 10; spacing: 6
                RowLayout {
                    Layout.fillWidth: true; spacing: 8
                    BusyIndicator { running: AppVoicePacks.busy; implicitWidth: 14; implicitHeight: 14 }
                    Label {
                        Layout.fillWidth: true; color: AppTheme.ink1; font.pixelSize: 12; font.weight: Font.Medium; elide: Text.ElideRight
                        text: AppVoicePacks.installing !== "" ? qsTr("Downloading %1… %2%").arg(AppVoicePacks.installing).arg(Math.round(AppVoicePacks.progress * 100)) : qsTr("Installing voice pack…")
                    }
                    TextButton { size: "compact"; text: qsTr("Cancel"); onClicked: AppVoicePacks.cancel() }
                }
                ProgressBar { Layout.fillWidth: true; value: AppVoicePacks.progress }
            }
        }

        Label { visible: AppVoicePacks.problem !== ""; Layout.fillWidth: true; text: AppVoicePacks.problem; color: AppTheme.danger; font.pixelSize: 12; wrapMode: Text.Wrap }

        Repeater {
            model: page.installedPacks
            delegate: ColumnLayout {
                id: packEntry
                required property var modelData; required property int index; property bool confirming: false
                Timer { running: packEntry.confirming; interval: 4000; onTriggered: packEntry.confirming = false }
                Layout.fillWidth: true; spacing: 8
                Rectangle { visible: packEntry.index > 0; Layout.fillWidth: true; Layout.preferredHeight: 1; color: AppTheme.hairline }
                RowLayout {
                    Layout.fillWidth: true; spacing: 12
                    ColumnLayout {
                        Layout.fillWidth: true; spacing: 1
                        Label { Layout.fillWidth: true; text: packEntry.modelData.title; color: AppTheme.ink1; font.pixelSize: 13; font.weight: Font.Medium; elide: Text.ElideRight }
                        Label {
                            id: packSubLabel; Layout.fillWidth: true; color: AppTheme.ink4; font.pixelSize: 11; elide: Text.ElideRight
                            visible: packSubLabel.text !== ""
                            text: {
                                const parts = []
                                if (packEntry.modelData.voiceCount > 0) parts.push(qsTr("%1 voices").arg(packEntry.modelData.voiceCount))
                                if (packEntry.modelData.license) parts.push(packEntry.modelData.license)
                                return parts.join(" · ")
                            }
                        }
                    }
                    Label { text: Format.size((packEntry.modelData.megabytes || 0) * 1024 * 1024, Qt.locale()); color: AppTheme.ink3; font.pixelSize: 12; font.features: ({ "tnum": 1 }) }
                    TextButton {
                        size: "compact"; enabled: !AppVoicePacks.busy; text: packEntry.confirming ? qsTr("Remove?") : qsTr("Remove")
                        Accessible.role: Accessible.Button; Accessible.name: packEntry.confirming ? qsTr("Confirm remove %1").arg(packEntry.modelData.title) : qsTr("Remove %1").arg(packEntry.modelData.title)
                        onClicked: {
                            if (!packEntry.confirming) { packEntry.confirming = true; return }
                            packEntry.confirming = false
                            if (AppVoices.previewing !== "") AppVoices.stopPreview()
                            if (AppNarration.active && AppNarration.voice.startsWith("builtin:")) AppNarration.stop()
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
            visible: catalogWrap.pendingPacks.length > 0; Layout.fillWidth: true; spacing: 8
            Rectangle { visible: page.installedPacks.length > 0; Layout.fillWidth: true; Layout.preferredHeight: 1; color: AppTheme.hairline }
            Repeater {
                model: catalogWrap.pendingPacks
                delegate: ColumnLayout {
                    id: catalogEntry
                    required property var modelData; required property int index
                    Layout.fillWidth: true; spacing: 8
                    Rectangle { visible: catalogEntry.index > 0; Layout.fillWidth: true; Layout.preferredHeight: 1; color: AppTheme.hairline }
                    RowLayout {
                        Layout.fillWidth: true; spacing: 12
                        ColumnLayout {
                            Layout.fillWidth: true; spacing: 1
                            Label { Layout.fillWidth: true; text: catalogEntry.modelData.title; color: AppTheme.ink1; font.pixelSize: 13; font.weight: Font.Medium; elide: Text.ElideRight }
                            Label { Layout.fillWidth: true; text: qsTr("%1 voices · %2 download").arg(catalogEntry.modelData.voiceCount).arg(Format.size(catalogEntry.modelData.bytes, Qt.locale())); color: AppTheme.ink3; font.pixelSize: 11; elide: Text.ElideRight }
                        }
                        TextButton {
                            size: "compact"; primary: page.installedPacks.length === 0 && catalogEntry.modelData.kind === "kokoro"
                            glyph: Icons.download; enabled: !AppVoicePacks.busy; text: qsTr("Download")
                            Accessible.role: Accessible.Button; Accessible.name: qsTr("Download %1").arg(catalogEntry.modelData.title)
                            onClicked: AppVoicePacks.installPack(catalogEntry.modelData.id)
                        }
                    }
                }
            }
        }

        Label {
            Layout.fillWidth: true
            text: qsTr("Individual Piper voices for 40+ more languages can be downloaded on demand in Narrator (V) while reading.")
            color: AppTheme.ink4; font.pixelSize: 11; wrapMode: Text.Wrap; lineHeight: 1.35
        }
    }

    // --- 4. Studio, Offline Pre-Download & Audiobook export ----------------
    SettingsCard {
        title: qsTr("Studio & audiobooks"); glyph: Icons.disc
        description: qsTr("Pre-download chapters for offline listening and export chaptered M4B audiobooks from the Narrator panel (V) while reading, or from any book's Details drawer.")

        SettingsRow {
            id: studioRow
            readonly property bool studioConnected: AppAi.localSpeechModel !== ""
            title: qsTr("Studio voice server")
            description: studioRow.studioConnected
                         ? qsTr("Connected to %1 (%2) · %3 Studio voices available.").arg(AppAi.localName).arg(AppAi.localSpeechModel).arg(AppVoices.studioVoices.length)
                         : qsTr("Connect an OpenAI-compatible local speech server in Settings › Intelligence for Studio voices.")
            TextButton { visible: AppAi.localSpeechModel !== ""; size: "compact"; text: qsTr("Refresh"); onClicked: { AppVoices.loadStudioVoices(); page.showToast(qsTr("Refreshed Studio voices")) } }
            TextButton { size: "compact"; ghost: AppAi.localSpeechModel !== ""; text: AppAi.localSpeechModel !== "" ? qsTr("Configure…") : qsTr("Set up…"); onClicked: page.openPageRequested("intelligence") }
        }

        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: AppTheme.hairline }

        SettingsRow {
            title: qsTr("Audiobook export folder")
            description: {
                const folder = AppAudioCache.audiobookFolder.replace(/^\/home\/[^/]+/, "~")
                return AppAudioCache.ffmpegAvailable
                       ? qsTr("Saved M4B files with chapter markers go to %1 · ffmpeg ready.").arg(folder)
                       : qsTr("%1 · ffmpeg not found on PATH (install ffmpeg to save M4B audiobooks).").arg(folder)
            }
            Badge { anchors.verticalCenter: parent.verticalCenter; showDot: true; where: AppAudioCache.ffmpegAvailable ? "local" : "cloud"; text: AppAudioCache.ffmpegAvailable ? qsTr("ffmpeg ready") : qsTr("ffmpeg missing") }
            TextButton { size: "compact"; text: qsTr("Open folder"); Accessible.role: Accessible.Button; Accessible.name: qsTr("Open audiobook export folder"); onClicked: AppAudioCache.openAudiobookFolder() }
        }

        ColumnLayout {
            visible: AppAudiobook.busy; Layout.fillWidth: true; spacing: 6
            RowLayout {
                Layout.fillWidth: true; spacing: 8
                BusyIndicator { running: AppAudiobook.busy; implicitWidth: 14; implicitHeight: 14 }
                Label { Layout.fillWidth: true; text: qsTr("Exporting M4B audiobook… %1%").arg(Math.round(AppAudiobook.progress * 100)); color: AppTheme.ink2; font.pixelSize: 12 }
                TextButton { size: "compact"; text: qsTr("Cancel"); onClicked: AppAudiobook.cancel() }
            }
            ProgressBar { Layout.fillWidth: true; value: AppAudiobook.progress }
        }

        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: AppTheme.hairline }

        SettingsRow {
            title: qsTr("Full cast narration (Labs)")
            description: qsTr("Opt-in: assign distinct voices to characters in Narrator (V) across Kokoro, OpenAI, ElevenLabs, and Gemini. Off by default.")
            Switch {
                id: fullCastSwitch
                Accessible.role: Accessible.CheckBox; Accessible.name: qsTr("Enable full cast narration")
                checked: labsPrefs.fullCast
                onToggled: labsPrefs.fullCast = fullCastSwitch.checked
            }
        }
    }

    // --- 5. Audio cache ----------------------------------------------------
    SettingsCard {
        id: cacheCard
        title: qsTr("Audio kept for listening again"); glyph: Icons.tray
        description: qsTr("Narration is cached on disk so chapters heard once replay instantly and cost nothing the second time.")
        property bool confirmingClear: false
        readonly property bool hasCachedAudio: AppAudioCache.clipCount > 0 || AppAudioCache.megabytes > 0
        Timer { running: cacheCard.confirmingClear; interval: 4000; onTriggered: cacheCard.confirmingClear = false }

        SettingsRow {
            title: AppAudioCache.clearing ? qsTr("Clearing audio cache…")
                 : cacheCard.hasCachedAudio ? qsTr("%1 kept on disk (%2 clips)").arg(Format.size(AppAudioCache.megabytes * 1024 * 1024, Qt.locale())).arg(AppAudioCache.clipCount.toLocaleString(Qt.locale(), 'f', 0))
                 : qsTr("No audio kept")
            description: cacheCard.hasCachedAudio
                         ? qsTr("Clearing removes cached clips; saved M4B audiobooks in %1 stay untouched.").arg(AppAudioCache.audiobookFolder.replace(/^\/home\/[^/]+/, "~")) : ""
            BusyIndicator { id: cacheClearBusy; visible: AppAudioCache.clearing; running: cacheClearBusy.visible; anchors.verticalCenter: parent.verticalCenter; implicitWidth: 16; implicitHeight: 16 }
            TextButton {
                size: "compact"; enabled: cacheCard.hasCachedAudio && !AppAudioCache.clearing
                text: cacheCard.confirmingClear ? qsTr("Clear cache?") : qsTr("Clear")
                Accessible.role: Accessible.Button; Accessible.name: cacheCard.confirmingClear ? qsTr("Confirm clear audio cache") : qsTr("Clear audio cache")
                onClicked: {
                    if (!cacheCard.confirmingClear) { cacheCard.confirmingClear = true; return }
                    cacheCard.confirmingClear = false; AppAudioCache.clear(); page.showToast(qsTr("Audio cache cleared"))
                }
            }
        }
    }
}
