pragma ComponentBehavior: Bound

import QtCore
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ClothboundCore
import "../components"

import "../components/Icons.js" as Icons
import "../components/Ui.js" as Ui

// Settings › Intelligence: Cloud AI (OpenAI, Anthropic, Gemini, OpenRouter),
// per-feature routing, local inference (WhereItRuns), Labs, and MCP.
ColumnLayout {
    id: page

    property var toastHost: null
    property bool replacing: false
    property bool showKeyText: false
    property bool confirmingRemoveKey: false
    property bool advancedRouting: false

    readonly property bool askingForKey: !AppAi.hasKey || page.replacing
    readonly property bool twoColumns: page.width >= 760
    readonly property bool budgetOpen: budgetLoader.wantOpen || !!(budgetLoader.instance && budgetLoader.instance.open)
    readonly property var activeProvider: {
        const list = AppAi.cloudProviders || []
        for (let i = 0; i < list.length; ++i)
            if (list[i].id === AppAi.cloudProvider)
                return list[i]
        return list.length > 0 ? list[0] : ({ id: AppAi.cloudProvider, name: AppAi.providerName, consoleUrl: "", defaultModel: "", supportsImages: false, supportsSpeech: false })
    }
    readonly property string mcpCommandPath: "clothbound-mcp"
    readonly property string flatpakId: (AppSystemCheck.machine && AppSystemCheck.machine.sandbox) ? String(AppSystemCheck.machine.sandbox) : ""
    readonly property string mcpDisplayCommand: page.flatpakId.length > 0 ? "flatpak run --command=clothbound-mcp " + page.flatpakId : page.mcpCommandPath

    spacing: 20

    Settings { id: mcpSettings; location: AppRuntime.settingsUrl; category: "ai"; property bool mcpEnabled: true }
    Timer { running: page.confirmingRemoveKey; interval: 4000; onTriggered: page.confirmingRemoveKey = false }

    function mcpConfigJson() {
        if (page.flatpakId.length > 0)
            return JSON.stringify({ mcpServers: { clothbound: { command: "flatpak", args: ["run", "--command=clothbound-mcp", page.flatpakId] } } }, null, 2)
        return JSON.stringify({
            mcpServers: {
                clothbound: {
                    command: page.mcpCommandPath,
                    args: []
                }
            }
        }, null, 2)
    }
    function closeBudget() { budgetLoader.closeSheet() }
    function cancelReplace() {
        page.replacing = false; page.showKeyText = false; page.confirmingRemoveKey = false
        keyInput.text = ""
    }
    onVisibleChanged: if (!page.visible && page.budgetOpen) page.closeBudget()

    function prepare() {
        keyInput.text = ""; modelInput.text = AppAi.cloudModel
        page.replacing = false; page.showKeyText = false; page.confirmingRemoveKey = false
        if (AppAi.hasKey && !AppAi.connected && !AppAi.checking && !AppAi.checkFailed) AppAi.check()
        if (!AppAi.localServers.length && !AppAi.findingLocal) AppAi.findLocal()
        AppLocalSetup.refresh(); AppSystemCheck.refresh()
    }
    function save() { if (keyInput.text.trim() !== "") AppAi.setKeyFor(AppAi.cloudProvider, keyInput.text) }
    function commitModel() {
        const clean = modelInput.text.trim()
        if (clean !== AppAi.cloudModel) AppAi.cloudModel = clean
    }
    function money(v) { return Number(v).toLocaleCurrencyString(Qt.locale("en_US"), "$") }
    function hostLabel(url) { return String(url || "").replace(/^https?:\/\//, "") }
    function formatCents(dollars) {
        const v = Number(dollars) || 0
        if (v < 0.01) return qsTr("less than 1¢")
        return v < 1.0 ? qsTr("%1¢").arg(Math.max(1, Math.round(v * 100))) : page.money(v)
    }
    function activeVoiceProviderName() {
        const list = AppAi.cloudVoiceProviders || []
        const cur = AppAi.cloudVoiceProvider
        for (let i = 0; i < list.length; ++i)
            if (list[i].id === cur) return String(list[i].name || "")
        return AppAi.providerName
    }
    function activeImageProviderName() {
        const active = String(AppAi.activeImageProviderName || "")
        if (active !== "") return active
        const list = AppAi.cloudImageProviders || []
        for (let i = 0; i < list.length; ++i)
            if (list[i].hasKey) return String(list[i].name || "")
        return qsTr("OpenAI / Gemini")
    }
    function hasImageProviderKey(id) {
        const list = AppAi.cloudImageProviders || []
        for (let i = 0; i < list.length; ++i)
            if (list[i].id === id) return !!list[i].hasKey
        return false
    }
    function narrationRoute() {
        const hasBuiltin = AppVoicePacks.engineInstalled && AppVoicePacks.installedVoiceCount > 0
        const hasStudio = AppAi.localSpeechModel !== ""
        const hasLocalVoice = hasBuiltin || hasStudio
        if (AppAi.preset !== "local" && AppAi.hasAnyCloudSpeechKey) return "cloud"
        if (!hasLocalVoice) return "none"
        return (hasStudio && !hasBuiltin && !AppAi.localIsLoopback) ? "remoteLocal" : "local"
    }
    function groupRoute(ids) {
        void(AppAi.overrideCount); void(AppAi.preset); void(AppAi.hasKey); void(AppAi.hasLocal)
        void(AppAi.localUrl); void(AppAi.localEmbeddingModel); void(AppAi.localSpeechModel); void(AppAi.canSpeak)
        void(AppAi.hasAnyCloudSpeechKey); void(AppAi.cloudVoiceProvider); void(AppAi.cloudVoiceProviders)
        void(AppAi.hasAnyCloudImageKey); void(AppAi.cloudImageProvider); void(AppAi.cloudImageProviders); void(AppAi.activeImageProviderName)
        void(AppVoicePacks.engineInstalled); void(AppVoicePacks.installedVoiceCount)
        if (!ids || ids.length === 0) return page.narrationRoute()
        let seenLocal = false, seenCloud = false, seenNone = false
        for (let i = 0; i < ids.length; ++i) {
            const r = AppAi.routeFor(ids[i])
            if (r === "local") seenLocal = true; else if (r === "cloud") seenCloud = true; else seenNone = true
        }
        if ((seenLocal ? 1 : 0) + (seenCloud ? 1 : 0) + (seenNone ? 1 : 0) > 1) return "mixed"
        if (seenLocal) return AppAi.localIsLoopback ? "local" : "remoteLocal"
        return seenCloud ? "cloud" : "none"
    }
    function groupOverride(ids) {
        void(AppAi.overrideCount); void(AppAi.preset)
        if (!ids || ids.length === 0) return ""
        const first = AppAi.overrideFor(ids[0])
        for (let i = 1; i < ids.length; ++i) if (AppAi.overrideFor(ids[i]) !== first) return "mixed"
        return first
    }
    function setGroupOverride(ids, route) { for (let i = 0; i < ids.length; ++i) AppAi.setOverride(ids[i], route) }
    function routePillWhere(route) { return route === "local" ? "local" : (route === "cloud" || route === "remoteLocal") ? "cloud" : "none" }
    function routePillLabel(route) {
        if (route === "mixed") return qsTr("Mixed")
        if (route === "local") return qsTr("This computer")
        if (route === "remoteLocal") return qsTr("Your server")
        return route === "cloud" ? AppAi.providerName : qsTr("Unavailable")
    }

    Connections {
        target: AppAi
        function onKeyChecked(ok, message) { void(message); if (ok) page.cancelReplace() }
        function onChanged() { if (!modelInput.activeFocus) modelInput.text = AppAi.cloudModel }
    }

    component PresetCard: AbstractButton {
        id: presetCard
        property string title
        property string description
        property bool recommended: false
        property bool selected: false
        hoverEnabled: true; focusPolicy: Qt.TabFocus
        implicitHeight: presetContent.implicitHeight + 28
        Accessible.role: Accessible.RadioButton; Accessible.name: presetCard.title
        Accessible.description: presetCard.description; Accessible.checked: presetCard.selected
        HoverHandler { cursorShape: Qt.PointingHandCursor }
        background: Rectangle {
            radius: Ui.radius(10, AppTheme.radius)
            color: presetCard.selected ? Ui.tint(AppTheme.accent, 0.10) : presetCard.hovered ? Ui.tint(AppTheme.ink1, 0.05) : Ui.tint(AppTheme.ink1, 0.03)
            border.width: presetCard.selected ? 1.5 : 1
            border.color: presetCard.selected ? Ui.tint(AppTheme.accent, 0.65) : Ui.tint(AppTheme.ink1, 0.08)
            Behavior on color { ColorAnimation { duration: AppTheme.reducedMotion ? 0 : 100 } }
            Rectangle {
                anchors.fill: parent; anchors.margins: -3; visible: presetCard.visualFocus
                radius: Ui.radius(13, AppTheme.radius); color: "transparent"; border.width: 2; border.color: AppTheme.accent
            }
        }
        contentItem: ColumnLayout {
            id: presetContent
            anchors.fill: parent; anchors.margins: 14; spacing: 6
            RowLayout {
                Layout.fillWidth: true; spacing: 8
                Rectangle {
                    Layout.preferredWidth: 16; Layout.preferredHeight: 16; radius: 8; color: "transparent"
                    border.width: presetCard.selected ? 5 : 1.5
                    border.color: presetCard.selected ? AppTheme.accent : AppTheme.ink4
                }
                Label { Layout.fillWidth: true; text: presetCard.title; color: AppTheme.ink1; font.pixelSize: 13; font.weight: Font.DemiBold; elide: Text.ElideRight }
                Rectangle {
                    visible: presetCard.recommended; implicitHeight: 18; implicitWidth: recLabel.implicitWidth + 12; radius: 9; color: AppTheme.accentSoft
                    Label { id: recLabel; anchors.centerIn: parent; text: qsTr("Recommended"); color: AppTheme.accentInk; font.pixelSize: 10; font.weight: Font.DemiBold }
                }
            }
            Label { Layout.fillWidth: true; text: presetCard.description; color: AppTheme.ink3; font.pixelSize: 12; lineHeight: 1.45; wrapMode: Text.Wrap }
        }
    }

    // --- Main two-column (or stacked) layout -------------------------------
    GridLayout {
        Layout.fillWidth: true
        columns: page.twoColumns ? 2 : 1
        columnSpacing: 24; rowSpacing: 22

        // --- Left column: Where it runs + Feature by feature ---------------
        ColumnLayout {
            Layout.fillWidth: true; Layout.alignment: Qt.AlignTop; spacing: 22

            ColumnLayout {
                Layout.fillWidth: true; spacing: 10
                Label { text: qsTr("Where it runs"); color: AppTheme.ink2; font.pixelSize: 13; font.weight: Font.DemiBold }
                GridLayout {
                    Layout.fillWidth: true; columns: page.width >= 520 ? 3 : 1; columnSpacing: 10; rowSpacing: 10
                    PresetCard {
                        Layout.fillWidth: true; Layout.fillHeight: true; title: qsTr("Cloud")
                        description: qsTr("%1 does everything. Best quality; costs a little.").arg(AppAi.providerName)
                        selected: AppAi.preset === "cloud"; onClicked: AppAi.preset = "cloud"
                    }
                    PresetCard {
                        Layout.fillWidth: true; Layout.fillHeight: true; title: qsTr("Hybrid"); recommended: true
                        description: qsTr("Quick things here, careful things with %1. Offline falls back here.").arg(AppAi.providerName)
                        selected: AppAi.preset === "hybrid"; onClicked: AppAi.preset = "hybrid"
                    }
                    PresetCard {
                        Layout.fillWidth: true; Layout.fillHeight: true; title: qsTr("This computer")
                        description: qsTr("Nothing leaves this computer. Cloud is never contacted.")
                        selected: AppAi.preset === "local"; onClicked: AppAi.preset = "local"
                    }
                }
            }

            ColumnLayout {
                Layout.fillWidth: true; spacing: 10
                Label { text: qsTr("Feature by feature"); color: AppTheme.ink2; font.pixelSize: 13; font.weight: Font.DemiBold }

                Rectangle {
                    Layout.fillWidth: true; implicitHeight: featureTableCol.implicitHeight
                    radius: Ui.radius(10, AppTheme.radius); color: Ui.tint(AppTheme.ink1, 0.03)
                    border.width: 1; border.color: Ui.tint(AppTheme.ink1, 0.07)

                    ColumnLayout {
                        id: featureTableCol
                        anchors.left: parent.left; anchors.right: parent.right; spacing: 0

                        readonly property var rows: {
                            void(AppAi.overrideCount); void(AppAi.preset); void(AppAi.hasKey); void(AppAi.hasLocal)
                            void(AppAi.cloudProvider); void(AppAi.providerName); void(AppAi.canSpeak)
                            void(AppAi.hasAnyCloudSpeechKey); void(AppAi.cloudVoiceProvider); void(AppAi.cloudVoiceProviders)
                            void(AppAi.hasAnyCloudImageKey); void(AppAi.cloudImageProvider); void(AppAi.cloudImageProviders); void(AppAi.activeImageProviderName)
                            void(AppIllustrator.cost)
                            void(AppVoicePacks.engineInstalled); void(AppVoicePacks.installedVoiceCount)
                            const picNote = AppAi.routeFor("illustrate") !== ""
                                ? qsTr("About %1 each").arg(page.formatCents(AppIllustrator.cost || 0.05))
                                : (AppAi.overrideFor("illustrate") === "local" || AppAi.preset === "local")
                                  ? qsTr("Disabled in local-only mode (cloud only)")
                                  : AppAi.hasAnyCloudImageKey
                                    ? qsTr("Needs a text model to describe scenes")
                                    : qsTr("Needs an OpenAI or Gemini key")
                            return [
                                { name: qsTr("Narration"), note: page.narrationRoute() === "none" ? qsTr("Download a built-in voice or add a cloud voice key in Settings › Voices") : qsTr("Falls back to a built-in voice here when offline"), ids: [], editable: false, cloudOnly: false, isPictures: false },
                                { name: qsTr("Scene moods"), note: qsTr("How the narrator reads each scene"), ids: ["director", "cast"], editable: true, cloudOnly: false, isPictures: false },
                                { name: qsTr("Define, translate, who's who"), note: qsTr("Short answers"), ids: ["define", "translate", "whoswho"], editable: true, cloudOnly: false, isPictures: false },
                                { name: qsTr("Explain, Previously…"), note: qsTr("Careful answers"), ids: ["explain", "recap"], editable: true, cloudOnly: false, isPictures: false },
                                { name: qsTr("Ask the book"), note: (AppAi.preset === "local" || AppAi.overrideFor("ask") === "local") ? (AppAi.hasLocal ? qsTr("Matched passages here · 32 GB for whole book") : qsTr("Needs a local model (32 GB for whole book)")) : qsTr("Reads the book up to your page"), ids: ["ask"], editable: true, cloudOnly: false, isPictures: false },
                                { name: qsTr("Search by meaning"), note: qsTr("Finds passages, not just words"), ids: ["search"], editable: true, cloudOnly: false, isPictures: false },
                                { name: qsTr("Pictures"), note: picNote, ids: ["illustrate"], editable: true, cloudOnly: true, isPictures: true }
                            ]
                        }

                        Repeater {
                            model: featureTableCol.rows
                            delegate: ColumnLayout {
                                id: featRow
                                required property var modelData
                                required property int index
                                readonly property string route: page.groupRoute(featRow.modelData.ids)
                                readonly property string currentOverride: page.groupOverride(featRow.modelData.ids)
                                Layout.fillWidth: true; spacing: 0

                                RowLayout {
                                    Layout.fillWidth: true; Layout.minimumHeight: 46; spacing: 12
                                    Layout.leftMargin: 14; Layout.rightMargin: 12; Layout.topMargin: 6; Layout.bottomMargin: 6
                                    Label { Layout.preferredWidth: 170; text: featRow.modelData.name; color: AppTheme.ink1; font.pixelSize: 13; font.weight: Font.Medium; wrapMode: Text.Wrap }
                                    Label { Layout.fillWidth: true; text: featRow.modelData.note; color: AppTheme.ink4; font.pixelSize: 12; wrapMode: Text.Wrap }
                                    ProviderPill {
                                        id: routePill
                                        showDot: true; interactive: !!featRow.modelData.editable
                                        where: page.routePillWhere(featRow.route)
                                        text: (featRow.modelData.ids.length === 0 && featRow.route === "cloud")
                                              ? page.activeVoiceProviderName()
                                              : (featRow.modelData.isPictures && featRow.route === "cloud")
                                                ? page.activeImageProviderName()
                                                : page.routePillLabel(featRow.route)
                                        Accessible.role: Accessible.Button
                                        Accessible.name: qsTr("%1 route: %2").arg(featRow.modelData.name).arg(routePill.text)
                                        onClicked: {
                                            if (featRow.modelData.isPictures)
                                                picturesMenu.popup(routePill, 0, routePill.height + 4)
                                            else if (featRow.modelData.editable)
                                                routeMenu.popup(routePill, 0, routePill.height + 4)
                                        }
                                        Menu {
                                            id: routeMenu
                                            MenuItem { text: qsTr("Follow preset"); checkable: true; checked: featRow.currentOverride === ""; onTriggered: page.setGroupOverride(featRow.modelData.ids, "") }
                                            MenuItem { text: AppAi.providerName; checkable: true; checked: featRow.currentOverride === "cloud"; onTriggered: page.setGroupOverride(featRow.modelData.ids, "cloud") }
                                            MenuItem { text: featRow.modelData.cloudOnly ? qsTr("Off (local only)") : qsTr("This computer"); checkable: true; checked: featRow.currentOverride === "local"; onTriggered: page.setGroupOverride(featRow.modelData.ids, "local") }
                                        }
                                        Menu {
                                            id: picturesMenu
                                            MenuItem {
                                                text: qsTr("Auto")
                                                checkable: true
                                                checked: featRow.currentOverride !== "local" && AppAi.cloudImageProvider === ""
                                                onTriggered: {
                                                    AppAi.cloudImageProvider = ""
                                                    AppAi.setOverride("illustrate", "")
                                                }
                                            }
                                            MenuItem {
                                                id: openaiPicItem
                                                readonly property bool ready: page.hasImageProviderKey("openai")
                                                text: openaiPicItem.ready ? qsTr("OpenAI") : qsTr("OpenAI (add key)")
                                                enabled: openaiPicItem.ready
                                                checkable: true
                                                checked: featRow.currentOverride !== "local" && AppAi.cloudImageProvider === "openai"
                                                onTriggered: {
                                                    AppAi.cloudImageProvider = "openai"
                                                    AppAi.setOverride("illustrate", AppAi.preset === "local" ? "cloud" : "")
                                                }
                                            }
                                            MenuItem {
                                                id: geminiPicItem
                                                readonly property bool ready: page.hasImageProviderKey("gemini")
                                                text: geminiPicItem.ready ? qsTr("Gemini") : qsTr("Gemini (add key)")
                                                enabled: geminiPicItem.ready
                                                checkable: true
                                                checked: featRow.currentOverride !== "local" && AppAi.cloudImageProvider === "gemini"
                                                onTriggered: {
                                                    AppAi.cloudImageProvider = "gemini"
                                                    AppAi.setOverride("illustrate", AppAi.preset === "local" ? "cloud" : "")
                                                }
                                            }
                                            MenuItem {
                                                text: qsTr("Off (local only)")
                                                checkable: true
                                                checked: featRow.currentOverride === "local"
                                                onTriggered: AppAi.setOverride("illustrate", "local")
                                            }
                                        }
                                    }
                                }
                                Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; visible: featRow.index < featureTableCol.rows.length - 1; color: Ui.tint(AppTheme.ink1, 0.05) }
                            }
                        }
                    }
                }

                Flow {
                    Layout.fillWidth: true; spacing: 14
                    Row { spacing: 6; Rectangle { anchors.verticalCenter: parent.verticalCenter; width: 6; height: 6; radius: 3; color: AppTheme.positive } Label { text: qsTr("On this computer, nothing leaves it"); color: AppTheme.ink4; font.pixelSize: 12 } }
                    Row {
                        spacing: 6
                        Rectangle { anchors.verticalCenter: parent.verticalCenter; width: 6; height: 6; radius: 3; color: AppTheme.cloud }
                        Label {
                            text: AppAi.hasLocal && !AppAi.localIsLoopback ? qsTr("Sent to %1 or your LAN server").arg(AppAi.providerName) : qsTr("Sent to %1, with your key").arg(AppAi.providerName)
                            color: AppTheme.ink4; font.pixelSize: 12
                        }
                    }
                }

                RowLayout {
                    Layout.fillWidth: true; spacing: 8
                    TextButton {
                        size: "compact"; ghost: true
                        text: page.advancedRouting ? qsTr("Hide per-feature overrides") : AppAi.overrideCount > 0 ? qsTr("Per-feature routing (%n custom)", "", AppAi.overrideCount) : qsTr("Advanced per-feature routing…")
                        Accessible.role: Accessible.Button; Accessible.name: text
                        onClicked: page.advancedRouting = !page.advancedRouting
                    }
                    Item { Layout.fillWidth: true }
                    TextButton {
                        size: "compact"; visible: AppAi.overrideCount > 0; text: qsTr("Reset to preset")
                        Accessible.role: Accessible.Button; Accessible.name: qsTr("Reset per-feature routing to preset")
                        onClicked: AppAi.clearOverrides()
                    }
                }

                Rectangle {
                    visible: page.advancedRouting; Layout.fillWidth: true; implicitHeight: advCol.implicitHeight + 24
                    radius: Ui.radius(10, AppTheme.radius); color: Ui.tint(AppTheme.ink1, 0.025); border.width: 1; border.color: Ui.tint(AppTheme.ink1, 0.07)
                    ColumnLayout {
                        id: advCol
                        anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top; anchors.margins: 12; spacing: 8
                        Repeater {
                            model: [
                                { id: "ask", label: qsTr("Ask about the book"), cloudOnly: false }, { id: "explain", label: qsTr("Explain a passage"), cloudOnly: false },
                                { id: "recap", label: qsTr("Previously… recaps"), cloudOnly: false }, { id: "whoswho", label: qsTr("Who's who"), cloudOnly: false },
                                { id: "define", label: qsTr("Define a word"), cloudOnly: false }, { id: "translate", label: qsTr("Translate"), cloudOnly: false },
                                { id: "search", label: qsTr("Search by meaning"), cloudOnly: false }, { id: "director", label: qsTr("Narration styles"), cloudOnly: false },
                                { id: "cast", label: qsTr("Full cast"), cloudOnly: false }, { id: "illustrate", label: qsTr("Pictures"), cloudOnly: true }
                            ]
                            delegate: RowLayout {
                                id: advRow
                                required property var modelData
                                readonly property string rawRoute: {
                                    void(AppAi.overrideCount); void(AppAi.preset); void(AppAi.hasKey); void(AppAi.hasLocal); void(AppAi.localUrl); void(AppAi.localEmbeddingModel); void(AppAi.cloudProvider)
                                    void(AppAi.hasAnyCloudImageKey); void(AppAi.cloudImageProvider); void(AppAi.activeImageProviderName)
                                    return AppAi.routeFor(advRow.modelData.id)
                                }
                                readonly property string displayRoute: advRow.rawRoute === "local" ? (AppAi.localIsLoopback ? "local" : "remoteLocal") : (advRow.rawRoute === "cloud" ? "cloud" : "none")
                                readonly property string override: { void(AppAi.overrideCount); void(AppAi.preset); return AppAi.overrideFor(advRow.modelData.id) }
                                Layout.fillWidth: true; spacing: 10
                                Label { Layout.fillWidth: true; text: advRow.modelData.label; color: AppTheme.ink2; font.pixelSize: 12; elide: Text.ElideRight }
                                Badge {
                                    showDot: true
                                    where: page.routePillWhere(advRow.displayRoute)
                                    text: (advRow.modelData.id === "illustrate" && advRow.displayRoute === "cloud")
                                          ? page.activeImageProviderName() : page.routePillLabel(advRow.displayRoute)
                                }
                                ComboBox {
                                    Layout.preferredWidth: 124
                                    Accessible.role: Accessible.ComboBox; Accessible.name: qsTr("%1 routing").arg(advRow.modelData.label)
                                    model: advRow.modelData.cloudOnly
                                           ? [qsTr("Auto"), page.activeImageProviderName(), qsTr("Off (local)")]
                                           : [qsTr("Auto"), AppAi.providerName, qsTr("Local")]
                                    currentIndex: advRow.override === "cloud" ? 1 : advRow.override === "local" ? 2 : 0
                                    onActivated: (index) => AppAi.setOverride(advRow.modelData.id, ["", "cloud", "local"][index])
                                }
                            }
                        }
                    }
                }
            }
        }

        // --- Right column (340 px): Unified Cloud AI + This computer -------
        ColumnLayout {
            Layout.preferredWidth: page.twoColumns ? 340 : -1
            Layout.minimumWidth: page.twoColumns ? 340 : 0
            Layout.maximumWidth: page.twoColumns ? 340 : 10000
            Layout.fillWidth: !page.twoColumns; Layout.alignment: Qt.AlignTop; spacing: 14

            Rectangle {
                Layout.fillWidth: true; implicitHeight: cloudCol.implicitHeight + 32
                radius: Ui.radius(10, AppTheme.radius); color: Ui.tint(AppTheme.ink1, 0.03); border.width: 1; border.color: Ui.tint(AppTheme.ink1, 0.07)

                ColumnLayout {
                    id: cloudCol
                    anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top; anchors.margins: 16; spacing: 12

                    RowLayout {
                        Layout.fillWidth: true; spacing: 8
                        Label { Layout.fillWidth: true; text: qsTr("Cloud AI"); color: AppTheme.ink1; font.pixelSize: 13; font.weight: Font.DemiBold }
                        BusyIndicator { visible: AppAi.checking; running: visible; implicitWidth: 14; implicitHeight: 14 }
                        Row {
                            spacing: 6
                            Rectangle {
                                anchors.verticalCenter: parent.verticalCenter; width: 7; height: 7; radius: 3.5
                                color: AppAi.checking ? AppTheme.cloud : AppAi.connected ? AppTheme.positive : AppAi.checkFailed ? AppTheme.danger : AppAi.hasKey ? AppTheme.cloud : AppTheme.ink4
                            }
                            Label {
                                anchors.verticalCenter: parent.verticalCenter
                                text: AppAi.checking ? qsTr("Checking…") : AppAi.connected ? qsTr("Connected") : AppAi.checkFailed ? qsTr("Connection failed") : AppAi.hasKey ? qsTr("Key saved") : qsTr("Not connected")
                                color: AppAi.checkFailed ? AppTheme.danger : AppTheme.ink3; font.pixelSize: 12
                            }
                        }
                    }

                    // Provider selector pills: OpenAI, Anthropic, Gemini, OpenRouter.
                    Flow {
                        Layout.fillWidth: true; spacing: 6
                        Repeater {
                            model: AppAi.cloudProviders
                            delegate: AbstractButton {
                                id: provBtn
                                required property var modelData
                                readonly property bool selected: AppAi.cloudProvider === provBtn.modelData.id
                                hoverEnabled: true; focusPolicy: Qt.TabFocus
                                implicitWidth: provRow.implicitWidth + 16; implicitHeight: 26
                                Accessible.role: Accessible.RadioButton; Accessible.checked: provBtn.selected
                                Accessible.name: String(provBtn.modelData.name || provBtn.modelData.id || "")
                                HoverHandler { cursorShape: Qt.PointingHandCursor }
                                onClicked: {
                                    if (!provBtn.selected) {
                                        page.cancelReplace()
                                        AppAi.cloudProvider = String(provBtn.modelData.id || "")
                                        modelInput.text = AppAi.cloudModel
                                    }
                                }
                                background: Rectangle {
                                    radius: Ui.radius(6, AppTheme.radius)
                                    color: provBtn.selected ? AppTheme.accentSoft : provBtn.hovered ? Ui.tint(AppTheme.ink1, 0.07) : Ui.tint(AppTheme.ink1, 0.04)
                                    border.width: 1; border.color: provBtn.selected ? Ui.tint(AppTheme.accent, 0.55) : Ui.tint(AppTheme.ink1, 0.08)
                                }
                                contentItem: Row {
                                    id: provRow; anchors.centerIn: parent; spacing: 5
                                    Rectangle { visible: !!provBtn.modelData.hasKey; anchors.verticalCenter: parent.verticalCenter; width: 6; height: 6; radius: 3; color: provBtn.modelData.verified ? AppTheme.positive : AppTheme.cloud }
                                    Label { anchors.verticalCenter: parent.verticalCenter; text: String(provBtn.modelData.name || provBtn.modelData.id || ""); color: provBtn.selected ? AppTheme.accentInk : AppTheme.ink2; font.pixelSize: 11; font.weight: provBtn.selected ? Font.DemiBold : Font.Normal }
                                }
                            }
                        }
                    }

                    Label {
                        Layout.fillWidth: true
                        text: !AppAi.hasKey ? qsTr("Add your own %1 key. Kept in the system keyring, never in a file.").arg(AppAi.providerName)
                            : AppAi.keyFromEnvironment ? qsTr("Your %1 key is in %2.").arg(AppAi.providerName).arg(AppAi.keyLocation)
                            : qsTr("Your %1 key is in the system keyring, never in a file.").arg(AppAi.providerName)
                        color: AppTheme.ink3; font.pixelSize: 12; wrapMode: Text.Wrap; lineHeight: 1.4
                    }

                    RowLayout {
                        Layout.fillWidth: true; visible: AppAi.hasKey && !page.replacing && AppAi.maskedKey !== ""; spacing: 8
                        Label { Layout.fillWidth: true; text: AppAi.maskedKey; color: AppTheme.ink2; font.pixelSize: 12; font.features: ({ "tnum": 1 }); elide: Text.ElideMiddle }
                        TextButton {
                            size: "compact"; ghost: true; enabled: !AppAi.checking; text: qsTr("Test")
                            Accessible.role: Accessible.Button; Accessible.name: qsTr("Test %1 connection").arg(AppAi.providerName)
                            onClicked: AppAi.check()
                        }
                    }

                    ColumnLayout {
                        Layout.fillWidth: true; visible: page.askingForKey; spacing: 8
                        RowLayout {
                            Layout.fillWidth: true; spacing: 6
                            TextField {
                                id: keyInput; Layout.fillWidth: true
                                echoMode: page.showKeyText ? TextInput.Normal : TextInput.Password
                                placeholderText: qsTr("Paste your %1 API key").arg(AppAi.providerName)
                                Accessible.role: Accessible.EditableText; Accessible.name: qsTr("%1 API key").arg(AppAi.providerName)
                                Keys.onReturnPressed: page.save(); Keys.onEnterPressed: page.save()
                                Keys.onEscapePressed: (event) => { if (page.replacing) { page.cancelReplace(); event.accepted = true } }
                            }
                            TextButton {
                                size: "compact"; ghost: true; text: page.showKeyText ? qsTr("Hide") : qsTr("Show")
                                Accessible.role: Accessible.Button; Accessible.name: page.showKeyText ? qsTr("Hide API key") : qsTr("Show API key")
                                onClicked: page.showKeyText = !page.showKeyText
                            }
                            TextButton {
                                size: "compact"; primary: true; text: qsTr("Save"); enabled: keyInput.text.trim() !== "" && !AppAi.checking
                                Accessible.role: Accessible.Button; Accessible.name: qsTr("Save %1 API key").arg(AppAi.providerName)
                                onClicked: page.save()
                            }
                        }
                        Label {
                            id: consoleLinkLabel; Layout.fillWidth: true
                            visible: String(page.activeProvider.consoleUrl || "") !== ""
                            textFormat: Text.StyledText
                            text: qsTr("Get a key at <a href=\"%1\">%2</a>.").arg(String(page.activeProvider.consoleUrl || "")).arg(page.hostLabel(page.activeProvider.consoleUrl))
                            color: AppTheme.ink4; linkColor: AppTheme.accentInk; font.pixelSize: 11; wrapMode: Text.Wrap
                            onLinkActivated: (link) => Qt.openUrlExternally(link)
                            HoverHandler { cursorShape: consoleLinkLabel.hoveredLink ? Qt.PointingHandCursor : Qt.ArrowCursor }
                        }
                    }

                    ColumnLayout {
                        Layout.fillWidth: true; spacing: 4
                        Label { text: qsTr("Model"); color: AppTheme.ink3; font.pixelSize: 11 }
                        RowLayout {
                            Layout.fillWidth: true; spacing: 6
                            TextField {
                                id: modelInput; Layout.fillWidth: true; text: AppAi.cloudModel
                                placeholderText: String(page.activeProvider.defaultModel || AppAi.textModel || qsTr("Provider default"))
                                Accessible.role: Accessible.EditableText; Accessible.name: qsTr("%1 model override").arg(AppAi.providerName)
                                onEditingFinished: page.commitModel(); Keys.onReturnPressed: page.commitModel(); Keys.onEnterPressed: page.commitModel()
                            }
                            TextButton {
                                size: "compact"; ghost: true; visible: AppAi.cloudModel !== ""; text: qsTr("Default")
                                Accessible.role: Accessible.Button; Accessible.name: qsTr("Reset model to provider default")
                                onClicked: { AppAi.cloudModel = ""; modelInput.text = "" }
                            }
                        }
                    }

                    Label {
                        Layout.fillWidth: true
                        visible: AppAi.status !== "" && !AppAi.checking && (AppAi.checkFailed || (!AppAi.connected && AppAi.status !== qsTr("No key yet") && AppAi.status !== qsTr("Ready")))
                        text: AppAi.status; color: AppTheme.danger; font.pixelSize: 11; wrapMode: Text.Wrap; lineHeight: 1.35
                    }

                    ColumnLayout {
                        Layout.fillWidth: true; spacing: 6
                        RowLayout {
                            Layout.fillWidth: true
                            Label { Layout.fillWidth: true; text: qsTr("This month"); color: AppTheme.ink1; font.pixelSize: 12 }
                            Label {
                                text: AppAi.unlimitedBudget ? qsTr("%1 · no limit").arg(page.money(AppAi.spentThisMonth))
                                    : AppAi.budget <= 0 ? qsTr("%1 · paused ($0)").arg(page.money(AppAi.spentThisMonth))
                                    : qsTr("%1 of %2").arg(page.money(AppAi.spentThisMonth)).arg(page.money(AppAi.budget))
                                color: !AppAi.unlimitedBudget && AppAi.budget > 0 && AppAi.spentThisMonth >= AppAi.budget ? AppTheme.danger : AppTheme.ink3
                                font.pixelSize: 12; font.features: ({ "tnum": 1 })
                            }
                        }
                        Rectangle {
                            id: spendTrack; Layout.fillWidth: true; Layout.preferredHeight: 6; radius: 3; color: Ui.tint(AppTheme.ink1, 0.08)
                            Rectangle {
                                width: spendTrack.width * (AppAi.unlimitedBudget ? 0 : Math.min(1, AppAi.budget > 0 ? AppAi.spentThisMonth / AppAi.budget : (AppAi.spentThisMonth > 0 ? 1 : 0)))
                                height: spendTrack.height; radius: 3
                                color: !AppAi.unlimitedBudget && AppAi.budget > 0 && AppAi.spentThisMonth >= AppAi.budget ? AppTheme.danger : AppAi.budget <= 0 || (!AppAi.unlimitedBudget && AppAi.spentThisMonth > AppAi.budget * 0.8) ? AppTheme.cloud : AppTheme.accent
                            }
                        }
                        Label {
                            Layout.fillWidth: true
                            text: AppAi.unlimitedBudget ? qsTr("No monthly cap is set.") : AppAi.budget <= 0 ? qsTr("Cloud spending is paused ($0 budget).") : qsTr("Clothbound stops and asks before going over.")
                            color: AppTheme.ink4; font.pixelSize: 11; wrapMode: Text.Wrap
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true; spacing: 8
                        TextButton {
                            size: "compact"; visible: AppAi.hasKey
                            text: page.replacing ? qsTr("Cancel") : (AppAi.keyFromEnvironment ? qsTr("Use another key") : qsTr("Change key"))
                            Accessible.role: Accessible.Button; Accessible.name: text
                            onClicked: { if (page.replacing) page.cancelReplace(); else { page.replacing = true; keyInput.forceActiveFocus() } }
                        }
                        TextButton {
                            size: "compact"; text: qsTr("Budget…")
                            Accessible.role: Accessible.Button; Accessible.name: qsTr("Monthly budget and usage")
                            onClicked: budgetLoader.openSheet()
                        }
                        Item { Layout.fillWidth: true }
                        TextButton {
                            size: "compact"; ghost: true; visible: page.replacing && AppAi.hasKey && !AppAi.keyFromEnvironment
                            text: page.confirmingRemoveKey ? qsTr("Remove key?") : qsTr("Remove")
                            Accessible.role: Accessible.Button; Accessible.name: qsTr("Remove %1 API key").arg(AppAi.providerName)
                            onClicked: {
                                if (!page.confirmingRemoveKey) { page.confirmingRemoveKey = true; return }
                                const removed = AppAi.providerName
                                page.cancelReplace(); AppAi.forgetKeyFor(AppAi.cloudProvider)
                                if (page.toastHost) page.toastHost.show(qsTr("%1 API key removed").arg(removed))
                            }
                        }
                    }
                }
            }

            WhereItRuns { Layout.fillWidth: true; toastHost: page.toastHost }
        }
    }

    Label {
        Layout.fillWidth: true
        text: (AppAi.preset === "local" && AppAi.hasLocal && AppAi.localIsLoopback
               ? qsTr("Running on this computer with %1: nothing is sent anywhere.").arg(AppAi.localName) : AppAi.privacyNote)
              + " " + qsTr("Clothbound sends only what a feature needs, and never text past where you're reading.")
        color: AppTheme.ink4; font.pixelSize: 12; wrapMode: Text.Wrap; lineHeight: 1.35
    }

    SettingsLabsCard { Layout.fillWidth: true }

    // --- Local agents (MCP) ------------------------------------------------
    Rectangle {
        id: mcpCard
        Layout.fillWidth: true; implicitHeight: mcpCol.implicitHeight + 32
        radius: Ui.radius(10, AppTheme.radius); color: Ui.tint(AppTheme.ink1, 0.03); border.width: 1; border.color: Ui.tint(AppTheme.ink1, 0.07)

        ColumnLayout {
            id: mcpCol
            anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top; anchors.margins: 16; spacing: 12
            RowLayout {
                Layout.fillWidth: true; spacing: 8
                Glyph { Layout.preferredWidth: 15; Layout.preferredHeight: 15; path: Icons.computer; color: mcpSettings.mcpEnabled ? AppTheme.accentInk : AppTheme.ink4 }
                Label { Layout.fillWidth: true; text: qsTr("Local agents (MCP)"); color: AppTheme.ink1; font.pixelSize: 13; font.weight: Font.DemiBold; elide: Text.ElideRight }
                Row {
                    spacing: 6
                    Rectangle { anchors.verticalCenter: parent.verticalCenter; width: 7; height: 7; radius: 3.5; color: mcpSettings.mcpEnabled ? AppTheme.positive : AppTheme.ink4 }
                    Label { anchors.verticalCenter: parent.verticalCenter; text: mcpSettings.mcpEnabled ? qsTr("Ready") : qsTr("Off"); color: AppTheme.ink3; font.pixelSize: 12 }
                }
            }
            Label {
                Layout.fillWidth: true
                text: qsTr("Let Antigravity, Claude Code, Cursor, or Codex search your private library and cite exact pages locally over stdio — nothing leaves your computer.")
                color: AppTheme.ink3; font.pixelSize: 12; wrapMode: Text.Wrap; lineHeight: 1.4
            }
            Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Ui.tint(AppTheme.ink1, 0.06) }
            SettingsRow {
                title: qsTr("Enable local MCP server")
                description: qsTr("Allow local MCP clients to query your books, outlines, passages, and marks (read-only).")
                Switch {
                    id: mcpSwitch
                    Accessible.role: Accessible.CheckBox; Accessible.name: qsTr("Enable local MCP server")
                    checked: mcpSettings.mcpEnabled; onToggled: mcpSettings.mcpEnabled = mcpSwitch.checked
                }
            }
            RowLayout {
                Layout.fillWidth: true; spacing: 10; opacity: mcpSettings.mcpEnabled ? 1.0 : 0.55
                Rectangle {
                    Layout.fillWidth: true; implicitHeight: 30; radius: Ui.radius(7, AppTheme.radius)
                    color: Ui.tint(AppTheme.ink1, 0.04); border.width: 1; border.color: Ui.tint(AppTheme.ink1, 0.06)
                    Label {
                        anchors.left: parent.left; anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter
                        anchors.leftMargin: 10; anchors.rightMargin: 10
                        text: page.mcpDisplayCommand; color: AppTheme.ink2; font.family: "monospace"; font.pixelSize: 12; elide: Text.ElideMiddle
                    }
                }
                TextButton {
                    size: "compact"; glyph: Icons.copy; text: qsTr("Copy MCP config")
                    Accessible.role: Accessible.Button; Accessible.name: qsTr("Copy MCP configuration")
                    onClicked: { AppReader.copyText(page.mcpConfigJson()); if (page.toastHost) page.toastHost.show(qsTr("Copied MCP config")) }
                }
            }
        }
    }

    Loader {
        id: budgetLoader
        property bool wantOpen: false
        property bool animatingOut: false
        readonly property var instance: budgetLoader.item
        active: budgetLoader.wantOpen || budgetLoader.animatingOut
        function openSheet() { budgetLoader.animatingOut = false; budgetLoader.wantOpen = true; if (budgetLoader.instance) budgetLoader.instance.show() }
        function closeSheet() {
            budgetLoader.wantOpen = false
            if (budgetLoader.instance && budgetLoader.instance.open) { budgetLoader.animatingOut = true; budgetLoader.instance.close() }
            else budgetLoader.animatingOut = false
        }
        sourceComponent: SettingsBudgetSheet {
            id: budgetSheetItem; toastHost: page.toastHost
            onClosed: {
                budgetLoader.animatingOut = budgetSheetItem.visible
                if (budgetLoader.animatingOut) budgetLoader.wantOpen = false
                else Qt.callLater(() => { if (!budgetLoader.instance || !budgetLoader.instance.open) { budgetLoader.wantOpen = false; budgetLoader.animatingOut = false } })
            }
            onVisibleChanged: if (!budgetSheetItem.visible && !budgetLoader.wantOpen) Qt.callLater(() => { if (!budgetLoader.wantOpen) budgetLoader.animatingOut = false })
        }
        onLoaded: if (budgetLoader.wantOpen && budgetLoader.instance) budgetLoader.instance.show()
    }
}
