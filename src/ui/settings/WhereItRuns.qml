pragma ComponentBehavior: Bound

import ClothboundCore
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../components"

import "../components/Format.js" as Format
import "../components/Icons.js" as Icons
import "../components/Ui.js" as Ui

// Right-column "This computer" card on Settings › Intelligence: hardware spec,
// local model server status (with live Test connection, model pickers, custom
// server URL, LAN opt-in toggle, guided or auto Ollama setup & model pull),
// compact hardware summary verdicts, and full benchmark with cancel & refresh.
Rectangle {
    id: section

    property var toastHost: null
    property string address: ""
    property bool configureOpen: false
    property bool otherServerOpen: false
    property bool detailsOpen: false

    function showToast(message) {
        if (section.toastHost)
            section.toastHost.show(message)
    }

    function normUrl(u) {
        return String(u || "").replace(/\/+$/, "").replace("://127.0.0.1", "://localhost").replace("://[::1]", "://localhost")
    }
    function modelsWithSaved(list, saved) {
        const out = [qsTr("None")].concat(list || [])
        if (saved && saved !== "" && out.indexOf(saved) < 0)
            out.push(saved)
        return out
    }

    readonly property bool reachable: AppAi.localUrl !== "" && AppAi.localServers.some(
        s => section.normUrl(s.url) === section.normUrl(AppAi.localUrl))
    readonly property var currentServer: {
        const current = section.normUrl(AppAi.localUrl)
        for (const s of AppAi.localServers)
            if (section.normUrl(s.url) === current)
                return s
        return null
    }
    readonly property bool currentIsOllama: section.currentServer ? section.currentServer.kind === "ollama"
                                          : (AppAi.localName === "Ollama" && AppLocalSetup.running)
    readonly property string modelsLine: {
        void(AppAi.localTextModel); void(AppAi.localEmbeddingModel); void(AppAi.localSpeechModel)
        const summary = AppAi.localModelsSummary()
        if (summary !== "")
            return summary
        if (AppAi.localUrl !== "")
            return AppAi.localUrl.replace(/^https?:\/\//, "")
        if (AppLocalSetup.textModel.model !== undefined)
            return qsTr("Recommended: %1").arg(AppLocalSetup.textModel.title)
        return qsTr("Not enough memory for a local model")
    }
    readonly property string hardwareLine: {
        const m = AppSystemCheck.machine
        if (!m.memoryGb)
            return ""
        const parts = [qsTr("%1 GB").arg(Math.round(m.memoryGb)), qsTr("%n cores", "", m.cores)]
        if (m.discreteGraphics && m.graphics)
            parts.push(m.graphicsMemoryGb > 0 ? qsTr("%1 GB GPU").arg(Math.round(m.graphicsMemoryGb)) : m.graphics)
        return parts.join(" · ")
    }

    implicitHeight: bodyCol.implicitHeight + 32
    radius: Ui.radius(10, AppTheme.radius)
    color: Ui.tint(AppTheme.ink1, 0.03)
    border.width: 1
    border.color: Ui.tint(AppTheme.ink1, 0.07)

    ColumnLayout {
        id: bodyCol
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.margins: 16
        spacing: 12

        // Card header: "This computer" + "16 GB · 8 cores"
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Label {
                Layout.fillWidth: true
                text: qsTr("This computer")
                color: AppTheme.ink1
                font.pixelSize: 13
                font.weight: Font.DemiBold
            }
            Label {
                visible: section.hardwareLine !== ""
                text: section.hardwareLine
                color: AppTheme.ink3
                font.pixelSize: 12
                elide: Text.ElideRight
            }
        }

        // Nested status box: status dot, server running state, active models
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: statusRow.implicitHeight + 20
            radius: Ui.radius(7, AppTheme.radius)
            color: Ui.tint(AppTheme.ink1, 0.04)

            RowLayout {
                id: statusRow
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: 10
                spacing: 10

                Rectangle {
                    Layout.alignment: Qt.AlignVCenter
                    Layout.preferredWidth: 7
                    Layout.preferredHeight: 7
                    radius: 3.5
                    color: AppAi.localUrl === "" ? (AppLocalSetup.running ? AppTheme.positive : AppTheme.ink4)
                         : section.reachable ? AppTheme.positive
                         : (AppAi.findingLocal || AppAi.testingLocal) ? AppTheme.cloud
                         : AppTheme.danger
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 1
                    Label {
                        Layout.fillWidth: true
                        text: AppAi.localUrl !== ""
                              ? (section.reachable || AppAi.findingLocal
                                 ? qsTr("%1 is running").arg(AppAi.localName)
                                 : qsTr("%1 is not running").arg(AppAi.localName))
                              : AppAi.findingLocal ? qsTr("Looking for model servers…")
                              : AppLocalSetup.running ? qsTr("Ollama is running")
                              : qsTr("No local model yet")
                        color: AppTheme.ink1
                        font.pixelSize: 13
                        font.weight: Font.Medium
                        elide: Text.ElideRight
                    }
                    Label {
                        Layout.fillWidth: true
                        text: section.modelsLine
                        color: AppTheme.ink3
                        font.pixelSize: 12
                        elide: Text.ElideRight
                    }
                }
                BusyIndicator {
                    visible: AppAi.findingLocal || AppAi.testingLocal
                    running: visible
                    implicitWidth: 16
                    implicitHeight: 16
                }
                TextButton {
                    visible: AppAi.localUrl !== ""
                    size: "compact"
                    ghost: true
                    text: section.configureOpen ? qsTr("Done") : qsTr("Configure")
                    Accessible.role: Accessible.Button
                    Accessible.name: section.configureOpen ? qsTr("Finish configuring local server") : qsTr("Configure local server")
                    onClicked: section.configureOpen = !section.configureOpen
                }
            }
        }

        // Live test result or local server probe error.
        Label {
            Layout.fillWidth: true
            visible: AppAi.localError !== "" || AppAi.localTestResult !== ""
            text: AppAi.localError !== "" ? AppAi.localError : AppAi.localTestResult
            color: AppAi.localError !== "" ? AppTheme.danger : AppTheme.positiveInk
            font.pixelSize: 11
            wrapMode: Text.Wrap
        }

        // Active Ollama pull / install progress (shown whether already configured or not).
        ColumnLayout {
            Layout.fillWidth: true
            visible: AppLocalSetup.waiting || AppLocalSetup.pulling || AppLocalSetup.status !== ""
                     || (AppLocalSetup.problem !== "" && (AppLocalSetup.canAutoInstall || AppLocalSetup.running))
            spacing: 6

            Label {
                Layout.fillWidth: true
                visible: AppLocalSetup.waiting
                text: qsTr("Finish in the terminal (it asks for your password), and Clothbound carries on by itself.")
                color: AppTheme.ink3
                font.pixelSize: 12
                wrapMode: Text.Wrap
            }
            RowLayout {
                Layout.fillWidth: true
                visible: AppLocalSetup.pulling || AppLocalSetup.waiting
                spacing: 8
                BusyIndicator { visible: AppLocalSetup.waiting; running: visible; implicitWidth: 14; implicitHeight: 14 }
                ProgressBar { Layout.fillWidth: true; visible: AppLocalSetup.pulling; value: AppLocalSetup.progress }
                TextButton {
                    size: "compact"
                    text: AppLocalSetup.pulling ? qsTr("Stop") : qsTr("Cancel")
                    onClicked: AppLocalSetup.cancel()
                }
            }
            Label {
                Layout.fillWidth: true
                visible: AppLocalSetup.status !== "" || (AppLocalSetup.problem !== "" && (AppLocalSetup.canAutoInstall || AppLocalSetup.running))
                text: (AppLocalSetup.problem !== "" && (AppLocalSetup.canAutoInstall || AppLocalSetup.running))
                      ? AppLocalSetup.problem : AppLocalSetup.status
                color: (AppLocalSetup.problem !== "" && (AppLocalSetup.canAutoInstall || AppLocalSetup.running))
                       ? AppTheme.danger : AppTheme.ink3
                font.pixelSize: 12
                wrapMode: Text.Wrap
            }
        }

        // --- Expanded local model & server controls (when configured) ------
        ColumnLayout {
            Layout.fillWidth: true
            visible: AppAi.localUrl !== "" && section.configureOpen
            spacing: 10

            GridLayout {
                Layout.fillWidth: true
                columns: 2
                columnSpacing: 10
                rowSpacing: 6

                Label { text: qsTr("Text"); color: AppTheme.ink3; font.pixelSize: 12 }
                Label {
                    Layout.fillWidth: true
                    visible: !section.currentServer
                    text: AppAi.localTextModel || qsTr("None")
                    color: AppAi.localTextModel ? AppTheme.ink1 : AppTheme.ink4
                    font.pixelSize: 12
                    elide: Text.ElideRight
                }
                ComboBox {
                    id: textModelCombo
                    readonly property var choices: section.currentServer ? section.modelsWithSaved(section.currentServer.textModels, AppAi.localTextModel) : []
                    Layout.fillWidth: true
                    visible: Boolean(section.currentServer)
                    Accessible.role: Accessible.ComboBox
                    Accessible.name: qsTr("Local text model")
                    model: textModelCombo.choices
                    currentIndex: Math.max(0, textModelCombo.choices.indexOf(AppAi.localTextModel))
                    onActivated: (index) => AppAi.useLocal(section.currentServer.kind, AppAi.localUrl,
                                                           index === 0 ? "" : textModelCombo.choices[index], AppAi.localEmbeddingModel, AppAi.localSpeechModel)
                }

                Label {
                    visible: !section.currentServer || section.currentServer.speechModels.length > 0 || AppAi.localSpeechModel !== ""
                    text: qsTr("Voices")
                    color: AppTheme.ink3
                    font.pixelSize: 12
                }
                Label {
                    Layout.fillWidth: true
                    visible: !section.currentServer || (section.currentServer.speechModels.length === 0 && AppAi.localSpeechModel === "")
                    text: AppAi.localSpeechModel || qsTr("None")
                    color: AppAi.localSpeechModel ? AppTheme.ink1 : AppTheme.ink4
                    font.pixelSize: 12
                    elide: Text.ElideRight
                }
                ComboBox {
                    id: speechModelCombo
                    readonly property var choices: section.currentServer ? section.modelsWithSaved(section.currentServer.speechModels, AppAi.localSpeechModel) : []
                    Layout.fillWidth: true
                    visible: Boolean(section.currentServer) && (section.currentServer.speechModels.length > 0 || AppAi.localSpeechModel !== "")
                    Accessible.role: Accessible.ComboBox
                    Accessible.name: qsTr("Local speech model")
                    model: speechModelCombo.choices
                    currentIndex: Math.max(0, speechModelCombo.choices.indexOf(AppAi.localSpeechModel))
                    onActivated: (index) => AppAi.useLocal(section.currentServer.kind, AppAi.localUrl, AppAi.localTextModel,
                                                           AppAi.localEmbeddingModel, index === 0 ? "" : speechModelCombo.choices[index])
                }

                Label { text: qsTr("Search"); color: AppTheme.ink3; font.pixelSize: 12 }
                Label {
                    Layout.fillWidth: true
                    visible: !section.currentServer
                    text: AppAi.localEmbeddingModel || qsTr("None")
                    color: AppAi.localEmbeddingModel ? AppTheme.ink1 : AppTheme.ink4
                    font.pixelSize: 12
                    elide: Text.ElideRight
                }
                ComboBox {
                    id: embedModelCombo
                    readonly property var choices: section.currentServer ? section.modelsWithSaved(section.currentServer.embeddingModels, AppAi.localEmbeddingModel) : []
                    Layout.fillWidth: true
                    visible: Boolean(section.currentServer)
                    Accessible.role: Accessible.ComboBox
                    Accessible.name: qsTr("Local search model")
                    model: embedModelCombo.choices
                    currentIndex: Math.max(0, embedModelCombo.choices.indexOf(AppAi.localEmbeddingModel))
                    onActivated: (index) => AppAi.useLocal(section.currentServer.kind, AppAi.localUrl, AppAi.localTextModel,
                                                           index === 0 ? "" : embedModelCombo.choices[index], AppAi.localSpeechModel)
                }
            }

            // One-click pull for missing Ollama embedding model or any Ollama model tag.
            ColumnLayout {
                Layout.fillWidth: true
                visible: section.currentIsOllama
                spacing: 6

                RowLayout {
                    Layout.fillWidth: true
                    visible: AppAi.localEmbeddingModel === "" && AppLocalSetup.searchModel.model !== undefined
                    spacing: 8
                    Label {
                        Layout.fillWidth: true
                        text: (AppLocalSetup.searchModel.bytes || 0) > 0
                              ? qsTr("Search model not installed (%1)").arg(Format.size(AppLocalSetup.searchModel.bytes, Qt.locale()))
                              : qsTr("Search model not installed")
                        color: AppTheme.ink3
                        font.pixelSize: 11
                        elide: Text.ElideRight
                    }
                    TextButton {
                        size: "compact"
                        enabled: !AppLocalSetup.pulling
                        text: qsTr("Pull %1").arg(AppLocalSetup.searchModel.title || AppLocalSetup.searchModel.model || "")
                        onClicked: AppLocalSetup.pullModel(AppLocalSetup.searchModel.model)
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 6
                    TextField {
                        id: pullModelInput
                        Layout.fillWidth: true
                        placeholderText: qsTr("Pull Ollama model (e.g. qwen3.5:4b)")
                        Accessible.role: Accessible.EditableText
                        Accessible.name: qsTr("Ollama model tag to pull")
                        Keys.onReturnPressed: if (pullModelInput.text.trim() !== "" && !AppLocalSetup.pulling) { AppLocalSetup.pullModel(pullModelInput.text.trim()); pullModelInput.text = "" }
                        Keys.onEnterPressed: if (pullModelInput.text.trim() !== "" && !AppLocalSetup.pulling) { AppLocalSetup.pullModel(pullModelInput.text.trim()); pullModelInput.text = "" }
                    }
                    TextButton {
                        size: "compact"
                        text: qsTr("Pull")
                        enabled: pullModelInput.text.trim() !== "" && !AppLocalSetup.pulling
                        onClicked: {
                            AppLocalSetup.pullModel(pullModelInput.text.trim())
                            pullModelInput.text = ""
                        }
                    }
                }
            }

            Label {
                Layout.fillWidth: true
                visible: AppAi.localContextWindow > 0
                text: qsTr("Context window: %1 tokens · %2")
                      .arg(AppAi.localContextWindow.toLocaleString(Qt.locale(), 'f', 0))
                      .arg(AppAi.localUrl.replace(/^https?:\/\//, ""))
                color: AppTheme.ink4
                font.pixelSize: 11
                elide: Text.ElideRight
            }

            // Explicit opt-in for connecting to non-loopback LAN AI servers.
            RowLayout {
                Layout.fillWidth: true
                spacing: 10
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 1
                    Label {
                        Layout.fillWidth: true
                        text: qsTr("Allow local network AI server")
                        color: AppTheme.ink1
                        font.pixelSize: 12
                        font.weight: Font.Medium
                    }
                    Label {
                        Layout.fillWidth: true
                        text: qsTr("Allow connecting to an Ollama or OpenAI-compatible server on your LAN instead of localhost only.")
                        color: AppTheme.ink4
                        font.pixelSize: 11
                        wrapMode: Text.Wrap
                    }
                }
                Switch {
                    Accessible.role: Accessible.CheckBox
                    Accessible.name: qsTr("Allow local network AI server")
                    checked: AppAi.localAllowLan
                    onToggled: AppAi.localAllowLan = checked
                }
            }

            // Other servers found, not yet in use.
            Repeater {
                model: AppAi.localServers.filter(s => section.normUrl(s.url) !== section.normUrl(AppAi.localUrl))
                delegate: RowLayout {
                    id: otherSrvRow
                    required property var modelData
                    readonly property int totalModels: otherSrvRow.modelData.textModels.length + otherSrvRow.modelData.embeddingModels.length + otherSrvRow.modelData.speechModels.length
                    Layout.fillWidth: true
                    spacing: 6
                    Label {
                        Layout.fillWidth: true
                        text: otherSrvRow.totalModels > 0
                              ? qsTr("%1 at %2 · %n models", "", otherSrvRow.totalModels).arg(otherSrvRow.modelData.name).arg(otherSrvRow.modelData.url.replace(/^https?:\/\//, ""))
                              : qsTr("%1 at %2 · no models yet").arg(otherSrvRow.modelData.name).arg(otherSrvRow.modelData.url.replace(/^https?:\/\//, ""))
                        color: AppTheme.ink3
                        font.pixelSize: 12
                        elide: Text.ElideRight
                    }
                    TextButton {
                        size: "compact"
                        text: qsTr("Use")
                        enabled: otherSrvRow.totalModels > 0
                        onClicked: AppAi.useLocal(otherSrvRow.modelData.kind, otherSrvRow.modelData.url, otherSrvRow.modelData.textModels[0] || "",
                                                  otherSrvRow.modelData.embeddingModels[0] || "", otherSrvRow.modelData.speechModels[0] || "")
                    }
                }
            }

            // Probe or connect to another OpenAI-compatible URL without forgetting current server first.
            RowLayout {
                Layout.fillWidth: true
                spacing: 6
                TextField {
                    id: customUrlInput
                    Layout.fillWidth: true
                    placeholderText: qsTr("Custom server URL (e.g. localhost:1234)")
                    Accessible.role: Accessible.EditableText
                    Accessible.name: qsTr("Custom local AI server URL")
                    onTextChanged: section.address = customUrlInput.text
                    Keys.onReturnPressed: if (customUrlInput.text.trim() !== "" && !AppAi.findingLocal) AppAi.findLocal(customUrlInput.text.trim())
                    Keys.onEnterPressed: if (customUrlInput.text.trim() !== "" && !AppAi.findingLocal) AppAi.findLocal(customUrlInput.text.trim())
                }
                TextButton {
                    size: "compact"
                    text: qsTr("Probe")
                    enabled: customUrlInput.text.trim() !== "" && !AppAi.findingLocal
                    onClicked: AppAi.findLocal(customUrlInput.text.trim())
                }
            }

            Flow {
                Layout.fillWidth: true
                spacing: 8
                TextButton {
                    size: "compact"
                    text: AppAi.testingLocal ? qsTr("Testing…") : qsTr("Test connection")
                    enabled: !AppAi.testingLocal && !AppAi.findingLocal
                    onClicked: AppAi.testLocal()
                }
                TextButton {
                    size: "compact"
                    text: qsTr("Find again")
                    enabled: !AppAi.findingLocal
                    onClicked: AppAi.findLocal(section.address)
                }
                TextButton {
                    size: "compact"
                    ghost: true
                    text: qsTr("Stop using it")
                    onClicked: {
                        section.configureOpen = false
                        AppAi.forgetLocal()
                    }
                }
            }
        }

        // --- Setup flow (when no local model server is configured yet) -----
        ColumnLayout {
            Layout.fillWidth: true
            visible: AppAi.localUrl === "" && !AppAi.findingLocal
            spacing: 8

            Repeater {
                model: AppAi.localServers
                delegate: RowLayout {
                    id: foundSrvRow
                    required property var modelData
                    readonly property int totalModels: foundSrvRow.modelData.textModels.length + foundSrvRow.modelData.embeddingModels.length + foundSrvRow.modelData.speechModels.length
                    Layout.fillWidth: true
                    spacing: 6
                    Label {
                        Layout.fillWidth: true
                        text: foundSrvRow.totalModels > 0
                              ? qsTr("%1 at %2 · %n models", "", foundSrvRow.totalModels).arg(foundSrvRow.modelData.name).arg(foundSrvRow.modelData.url.replace(/^https?:\/\//, ""))
                              : qsTr("%1 at %2 · no models yet").arg(foundSrvRow.modelData.name).arg(foundSrvRow.modelData.url.replace(/^https?:\/\//, ""))
                        color: AppTheme.ink2
                        font.pixelSize: 12
                        elide: Text.ElideRight
                    }
                    TextButton {
                        size: "compact"
                        text: qsTr("Use")
                        enabled: foundSrvRow.totalModels > 0
                        onClicked: AppAi.useLocal(foundSrvRow.modelData.kind, foundSrvRow.modelData.url, foundSrvRow.modelData.textModels[0] || "",
                                                  foundSrvRow.modelData.embeddingModels[0] || "", foundSrvRow.modelData.speechModels[0] || "")
                    }
                }
            }

            // Guided setup box when auto-install is unavailable (Flatpak / non-Omarchy).
            Rectangle {
                visible: AppLocalSetup.textModel.model !== undefined && !AppLocalSetup.canAutoInstall && !AppLocalSetup.running
                Layout.fillWidth: true
                implicitHeight: guidedCol.implicitHeight + 20
                radius: Ui.radius(8, AppTheme.radius)
                color: Ui.tint(AppTheme.ink1, 0.04)
                border.width: 1
                border.color: AppTheme.hairline

                ColumnLayout {
                    id: guidedCol
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: 10
                    spacing: 8

                    Label {
                        Layout.fillWidth: true
                        text: AppLocalSetup.inFlatpak
                              ? qsTr("Install or start Ollama on your host system, then click Check again:")
                              : qsTr("Install or start Ollama in a terminal, then click Check again:")
                        color: AppTheme.ink2
                        font.pixelSize: 12
                        wrapMode: Text.Wrap
                        lineHeight: 1.35
                    }

                    Rectangle {
                        visible: AppLocalSetup.installCommand !== ""
                        Layout.fillWidth: true
                        implicitHeight: cmdLbl.implicitHeight + 12
                        radius: Ui.radius(6, AppTheme.radius)
                        color: Ui.tint(AppTheme.ink1, 0.05)
                        border.width: 1
                        border.color: AppTheme.hairline

                        Label {
                            id: cmdLbl
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            anchors.leftMargin: 8
                            anchors.rightMargin: 8
                            text: AppLocalSetup.installCommand
                            textFormat: Text.PlainText
                            color: AppTheme.ink1
                            font.family: "monospace"
                            font.pixelSize: 11
                            wrapMode: Text.WrapAnywhere
                        }
                    }

                    Flow {
                        Layout.fillWidth: true
                        spacing: 6
                        TextButton {
                            visible: AppLocalSetup.installCommand !== ""
                            size: "compact"
                            glyph: Icons.copy
                            text: qsTr("Copy")
                            Accessible.role: Accessible.Button
                            Accessible.name: qsTr("Copy Ollama install command")
                            onClicked: {
                                AppReader.copyText(AppLocalSetup.installCommand)
                                section.showToast(qsTr("Copied command"))
                            }
                        }
                        TextButton {
                            size: "compact"
                            ghost: true
                            glyph: Icons.external
                            text: "ollama.com"
                            Accessible.role: Accessible.Link
                            Accessible.name: qsTr("Open ollama.com")
                            onClicked: Qt.openUrlExternally("https://ollama.com/download")
                        }
                        TextButton {
                            size: "compact"
                            primary: true
                            text: qsTr("Check again")
                            Accessible.role: Accessible.Button
                            Accessible.name: qsTr("Check again for local Ollama server")
                            onClicked: {
                                AppLocalSetup.refresh()
                                AppAi.findLocal(section.address)
                            }
                        }
                    }
                }
            }

            Flow {
                Layout.fillWidth: true
                visible: AppLocalSetup.textModel.model !== undefined
                spacing: 8
                TextButton {
                    visible: AppLocalSetup.canAutoInstall && !AppLocalSetup.running
                    size: "compact"
                    primary: true
                    enabled: !AppLocalSetup.waiting
                    text: AppLocalSetup.installed ? qsTr("Start Ollama") : qsTr("Install Ollama")
                    onClicked: AppLocalSetup.install()
                }
                TextButton {
                    id: downloadLocalBtn
                    visible: AppLocalSetup.running
                    size: "compact"
                    primary: true
                    enabled: !AppLocalSetup.pulling
                    readonly property bool have: AppAi.localServers.some(
                        server => server.kind === "ollama" && server.textModels.indexOf(AppLocalSetup.textModel.model) >= 0)
                    text: downloadLocalBtn.have ? qsTr("Use %1").arg(AppLocalSetup.textModel.title || "")
                          : (AppLocalSetup.textModel.bytes || 0) > 0
                            ? qsTr("Download %1 (%2)").arg(AppLocalSetup.textModel.title || "")
                                                      .arg(Format.size(AppLocalSetup.textModel.bytes, Qt.locale()))
                            : qsTr("Download %1").arg(AppLocalSetup.textModel.title || "")
                    onClicked: downloadLocalBtn.have ? AppLocalSetup.useExisting() : AppLocalSetup.download()
                }
                TextButton {
                    size: "compact"
                    ghost: true
                    visible: !AppLocalSetup.waiting && !AppLocalSetup.pulling
                    text: section.otherServerOpen ? qsTr("Hide") : qsTr("Other server…")
                    onClicked: section.otherServerOpen = !section.otherServerOpen
                }
            }

            // Custom server address (llama.cpp, LM Studio, vLLM).
            ColumnLayout {
                Layout.fillWidth: true
                visible: section.otherServerOpen || AppLocalSetup.textModel.model === undefined
                spacing: 6
                Label {
                    Layout.fillWidth: true
                    text: qsTr("Already run llama.cpp, LM Studio, or vLLM? Start it, then Find or enter its address:")
                    color: AppTheme.ink4
                    font.pixelSize: 11
                    wrapMode: Text.Wrap
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 6
                    TextField {
                        id: addressInput
                        Layout.fillWidth: true
                        placeholderText: qsTr("localhost:1234")
                        Accessible.role: Accessible.EditableText
                        Accessible.name: qsTr("Local AI server address")
                        onTextChanged: section.address = addressInput.text
                        Keys.onReturnPressed: if (addressInput.text.trim() !== "" && !AppAi.findingLocal) AppAi.findLocal(addressInput.text.trim())
                        Keys.onEnterPressed: if (addressInput.text.trim() !== "" && !AppAi.findingLocal) AppAi.findLocal(addressInput.text.trim())
                    }
                    TextButton {
                        size: "compact"
                        text: addressInput.text.trim() !== "" ? qsTr("Connect") : qsTr("Find")
                        enabled: !AppAi.findingLocal
                        onClicked: AppAi.findLocal(addressInput.text.trim())
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 10
                    Label {
                        Layout.fillWidth: true
                        text: qsTr("Allow local network AI server")
                        color: AppTheme.ink3
                        font.pixelSize: 11
                        wrapMode: Text.Wrap
                    }
                    Switch {
                        Accessible.role: Accessible.CheckBox
                        Accessible.name: qsTr("Allow local network AI server")
                        checked: AppAi.localAllowLan
                        onToggled: AppAi.localAllowLan = checked
                    }
                }
            }
        }

        // --- 3 compact hardware capability rows (check / amber info SVGs) --
        ColumnLayout {
            Layout.fillWidth: true
            visible: AppSystemCheck.summaryVerdicts.length > 0
            spacing: 8

            Repeater {
                model: AppSystemCheck.summaryVerdicts
                delegate: RowLayout {
                    id: sumRow
                    required property var modelData
                    Layout.fillWidth: true
                    spacing: 8
                    Glyph {
                        Layout.preferredWidth: 14
                        Layout.preferredHeight: 14
                        stroke: sumRow.modelData.level === "good" ? 2.4 : 2.1
                        path: sumRow.modelData.level === "good" ? Icons.check : Icons.infoCircle
                        color: sumRow.modelData.level === "good" ? AppTheme.positive
                             : sumRow.modelData.level === "slow" ? AppTheme.cloud : AppTheme.ink4
                    }
                    Label {
                        Layout.fillWidth: true
                        text: sumRow.modelData.feature
                        color: AppTheme.ink1
                        font.pixelSize: 12
                        elide: Text.ElideRight
                    }
                    Label {
                        text: sumRow.modelData.detail
                        color: AppTheme.ink3
                        font.pixelSize: 12
                    }
                }
            }
        }

        // --- Benchmark button + Cancel + optional full report toggle -------
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            TextButton {
                size: "compact"
                text: AppSystemCheck.running ? qsTr("Testing…")
                    : AppSystemCheck.verdicts.length ? qsTr("Test again")
                    : qsTr("Test this computer")
                enabled: !AppSystemCheck.running
                onClicked: AppSystemCheck.run()
            }
            TextButton {
                size: "compact"
                visible: AppSystemCheck.running
                text: qsTr("Cancel")
                onClicked: AppSystemCheck.cancel()
            }
            BusyIndicator {
                visible: AppSystemCheck.running
                running: visible
                implicitWidth: 16
                implicitHeight: 16
            }
            Item { Layout.fillWidth: true }
            TextButton {
                size: "compact"
                ghost: true
                visible: AppSystemCheck.verdicts.length > 0 || AppSystemCheck.machine.memoryGb > 0
                text: section.detailsOpen ? qsTr("Hide details") : qsTr("Details")
                onClicked: section.detailsOpen = !section.detailsOpen
            }
        }

        // Detailed hardware & measured benchmark breakdown.
        ColumnLayout {
            Layout.fillWidth: true
            visible: section.detailsOpen
            spacing: 8

            Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: AppTheme.hairline }

            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                Label {
                    Layout.fillWidth: true
                    text: {
                        const m = AppSystemCheck.machine || ({})
                        const lines = []
                        if (m.processor)
                            lines.push(m.processor)
                        if (m.memoryGb > 0)
                            lines.push(qsTr("Memory: %1 GB total (%2 GB free)")
                                       .arg(Number(m.memoryGb).toLocaleString(Qt.locale(), 'f', 1))
                                       .arg(Number(m.availableGb || 0).toLocaleString(Qt.locale(), 'f', 1)))
                        if (m.graphics)
                            lines.push(m.graphicsMemoryGb > 0
                                       ? qsTr("Graphics: %1 (%2 GB)").arg(m.graphics).arg(Math.round(m.graphicsMemoryGb))
                                       : qsTr("Graphics: %1").arg(m.graphics))
                        if (m.features && m.features.length > 0)
                            lines.push(qsTr("Acceleration: %1").arg(m.features.join(", ")))
                        return lines.join("\n")
                    }
                    visible: text !== ""
                    color: AppTheme.ink3
                    font.pixelSize: 11
                    wrapMode: Text.Wrap
                    lineHeight: 1.35
                }
                TextButton {
                    Layout.alignment: Qt.AlignTop
                    size: "compact"
                    ghost: true
                    text: qsTr("Refresh")
                    onClicked: AppSystemCheck.refresh(true)
                }
            }

            Repeater {
                model: AppSystemCheck.verdicts
                delegate: RowLayout {
                    id: verdRow
                    required property var modelData
                    Layout.fillWidth: true
                    spacing: 8
                    Rectangle {
                        Layout.alignment: Qt.AlignTop
                        Layout.topMargin: 5
                        Layout.preferredWidth: 6
                        Layout.preferredHeight: 6
                        radius: 3
                        color: verdRow.modelData.level === "good" ? AppTheme.positive
                             : verdRow.modelData.level === "slow" ? AppTheme.cloud : AppTheme.ink4
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 1
                        Label {
                            Layout.fillWidth: true
                            text: verdRow.modelData.feature + " · " + verdRow.modelData.verdict
                            color: AppTheme.ink2
                            font.pixelSize: 12
                            wrapMode: Text.Wrap
                        }
                        Label {
                            Layout.fillWidth: true
                            visible: verdRow.modelData.detail !== ""
                            text: verdRow.modelData.detail
                            color: AppTheme.ink4
                            font.pixelSize: 11
                            wrapMode: Text.Wrap
                        }
                    }
                }
            }

            Label {
                Layout.fillWidth: true
                visible: AppSystemCheck.recommendation !== ""
                text: qsTr("Tier: %1. %2").arg(AppSystemCheck.tier).arg(AppSystemCheck.recommendation)
                color: AppTheme.ink3
                font.pixelSize: 12
                wrapMode: Text.Wrap
                lineHeight: 1.35
            }
        }
    }
}
