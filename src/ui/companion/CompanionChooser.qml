pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ClothboundCore
import "../components"

import "../components/Format.js" as Format
import "../components/Icons.js" as Icons
import "../components/Ui.js" as Ui

// The companion's first question (J5), when there's no key and no model:
// where should it run? Cloud AI with the reader's key (OpenAI, Anthropic,
// Gemini, or OpenRouter), this computer, or not now.
ColumnLayout {
    id: chooser

    // Kept for caller compatibility; inherits app-chrome palette from CompanionPanel.
    property var look
    property string scopeDescription: ""
    property bool userPicked: false
    property string pick: "cloud"
    property string keyError: ""
    property bool showKey: false
    property bool commandCopied: false

    readonly property var orderedProviders: {
        const raw = AppAi.cloudProviders || []
        const order = ["openai", "anthropic", "gemini", "openrouter"]
        const byId = {}
        for (let i = 0; i < raw.length; ++i) {
            const p = raw[i]
            if (p && p.id)
                byId[String(p.id)] = p
        }
        const out = []
        for (let j = 0; j < order.length; ++j) {
            if (byId[order[j]])
                out.push(byId[order[j]])
        }
        for (let k = 0; k < raw.length; ++k) {
            const p = raw[k]
            if (p && p.id && order.indexOf(String(p.id)) < 0)
                out.push(p)
        }
        return out
    }
    readonly property string selectedProviderId: {
        const active = String(AppAi.cloudProvider || "")
        const list = chooser.orderedProviders
        for (let i = 0; i < list.length; ++i) {
            if (String(list[i].id || "") === active)
                return active
        }
        return list.length > 0 ? String(list[0].id || "gemini") : "gemini"
    }
    readonly property var selectedProvider: {
        const list = chooser.orderedProviders
        for (let i = 0; i < list.length; ++i) {
            if (String(list[i].id || "") === chooser.selectedProviderId)
                return list[i]
        }
        return {
            id: "gemini",
            name: "Gemini",
            consoleUrl: "https://aistudio.google.com/apikey",
            checking: AppAi.checking,
            connected: AppAi.connected,
            hasKey: AppAi.hasKey
        }
    }
    readonly property string selectedProviderName: String(chooser.selectedProvider.name || AppAi.providerName || qsTr("Cloud AI"))
    readonly property string selectedConsoleUrl: String(chooser.selectedProvider.consoleUrl || "")
    readonly property string selectedConsoleHost: chooser.selectedConsoleUrl.replace(/^https?:\/\//, "")
    readonly property bool selectedProviderChecking: Boolean(chooser.selectedProvider.checking) || AppAi.checking

    readonly property bool localOffered: AppLocalSetup.textModel.model !== undefined
    readonly property bool haveModel: {
        if (!chooser.localOffered)
            return false
        const targetModel = String(AppLocalSetup.textModel.model || "")
        const servers = AppAi.localServers || []
        for (let i = 0; i < servers.length; ++i) {
            const s = servers[i]
            if (s && s.kind === "ollama" && s.textModels && s.textModels.indexOf(targetModel) >= 0)
                return true
        }
        return false
    }
    readonly property string downloadSize: {
        const textBytes = Number(AppLocalSetup.textModel.bytes) || 0
        const searchBytes = Number(AppLocalSetup.searchModel.bytes) || 0
        const total = textBytes + searchBytes
        return total > 0 ? Format.size(total, Qt.locale()) : ""
    }

    signal notNow()
    signal toastMessage(string message)

    function selectPick(choice) {
        chooser.userPicked = true
        chooser.pick = choice
        if (choice === "cloud")
            Qt.callLater(() => { if (chooser && chooser.visible && chooser.pick === "cloud" && keyField) keyField.forceActiveFocus() })
    }

    onLocalOfferedChanged: {
        if (!chooser.userPicked)
            chooser.pick = chooser.localOffered ? "local" : "cloud"
    }

    Timer {
        id: commandCopiedTimer
        interval: 1500
        onTriggered: chooser.commandCopied = false
    }

    Connections {
        target: AppAi
        function onKeyChecked(ok, message) {
            chooser.keyError = ok ? "" : (message || qsTr("Couldn't verify this key."))
            if (ok) {
                keyField.text = ""
                chooser.showKey = false
            }
        }
    }

    spacing: 14

    // Reassure the reader when they invoked Companion with a specific question or selection.
    Rectangle {
        Layout.fillWidth: true
        visible: AppCompanion.hasPendingSetup && AppCompanion.pendingSetupLabel !== ""
        implicitHeight: pendingRow.implicitHeight + 16
        radius: Ui.radius(9, AppTheme.radius)
        color: AppTheme.accentSoft
        border.width: 1
        border.color: Ui.tint(AppTheme.accent, 0.28)
        RowLayout {
            id: pendingRow
            anchors.fill: parent
            anchors.leftMargin: 10
            anchors.rightMargin: 10
            anchors.topMargin: 8
            anchors.bottomMargin: 8
            spacing: 8
            Glyph {
                Layout.preferredWidth: 13
                Layout.preferredHeight: 13
                stroke: 1.9
                path: Icons.sparkle
                color: AppTheme.accentInk
            }
            Label {
                Layout.fillWidth: true
                text: qsTr("Up next once ready: %1").arg(AppCompanion.pendingSetupLabel)
                color: AppTheme.accentInk
                font.pixelSize: 12
                font.weight: Font.Medium
                elide: Text.ElideRight
            }
        }
    }

    ColumnLayout {
        Layout.fillWidth: true
        spacing: 6
        Label {
            Layout.fillWidth: true
            text: qsTr("Ask about the book as you read")
            color: AppTheme.ink1
            font.pixelSize: 16
            font.weight: Font.DemiBold
            wrapMode: Text.Wrap
        }
        Label {
            Layout.fillWidth: true
            text: chooser.scopeDescription || qsTr("It never reads past your page. To answer, it needs a model: choose where it runs. You can change this any time.")
            color: AppTheme.ink3
            font.pixelSize: 13
            wrapMode: Text.Wrap
            lineHeight: 1.5
        }
    }

    ButtonGroup { id: picks }
    ColumnLayout {
        Layout.fillWidth: true
        spacing: 8

        OptionCard {
            Layout.fillWidth: true
            ButtonGroup.group: picks
            title: qsTr("Cloud AI, with your key")
            description: qsTr("The best answers, including the whole book so far. Costs a little; you set the budget.")
            tone: AppTheme.cloud
            checked: chooser.pick === "cloud"
            Accessible.role: Accessible.RadioButton
            Accessible.name: qsTr("Cloud AI, with your key")
            onClicked: chooser.selectPick("cloud")
        }
        OptionCard {
            Layout.fillWidth: true
            ButtonGroup.group: picks
            visible: chooser.localOffered
            title: qsTr("This computer")
            description: qsTr("Free and private. Short answers are quick here; long ones are better with a cloud model.")
            tone: AppTheme.positive
            checked: chooser.pick === "local"
            Accessible.role: Accessible.RadioButton
            Accessible.name: qsTr("This computer")
            onClicked: chooser.selectPick("local")
        }
        OptionCard {
            Layout.fillWidth: true
            ButtonGroup.group: picks
            title: qsTr("Not now")
            description: qsTr("Keep reading without it.")
            tone: AppTheme.ink4
            checked: chooser.pick === "later"
            Accessible.role: Accessible.RadioButton
            Accessible.name: qsTr("Not now")
            onClicked: chooser.selectPick("later")
        }
    }

    // --- Step 1: Cloud AI with your key ------------------------------------
    ColumnLayout {
        visible: chooser.pick === "cloud"
        Layout.fillWidth: true
        Layout.topMargin: 4
        spacing: 8

        // 4-provider selector pills (OpenAI | Anthropic | Gemini | OpenRouter).
        Flow {
            Layout.fillWidth: true
            visible: chooser.orderedProviders.length > 1
            spacing: 6
            Repeater {
                model: chooser.orderedProviders
                delegate: AbstractButton {
                    id: providerPill
                    required property var modelData
                    readonly property string providerId: String(providerPill.modelData.id || "")
                    readonly property string providerTitle: String(providerPill.modelData.name || providerPill.providerId)
                    readonly property bool selected: chooser.selectedProviderId === providerPill.providerId

                    implicitHeight: 26
                    implicitWidth: pillLabel.implicitWidth + 18
                    hoverEnabled: true
                    focusPolicy: Qt.TabFocus
                    Accessible.role: Accessible.RadioButton
                    Accessible.name: providerPill.providerTitle
                    Accessible.checked: providerPill.selected
                    HoverHandler { cursorShape: Qt.PointingHandCursor }
                    onClicked: {
                        chooser.keyError = ""
                        AppAi.cloudProvider = providerPill.providerId
                    }
                    background: Rectangle {
                        radius: Ui.radius(13, AppTheme.radius)
                        color: providerPill.selected ? AppTheme.accentSoft
                             : providerPill.pressed ? AppTheme.fillPressed
                             : providerPill.hovered ? AppTheme.fillHover : AppTheme.fill
                        border.width: providerPill.selected ? 1 : 0
                        border.color: AppTheme.accent
                        Behavior on color { enabled: !AppTheme.reducedMotion; ColorAnimation { duration: 90 } }
                        Rectangle {
                            anchors.fill: parent
                            anchors.margins: -3
                            visible: providerPill.visualFocus
                            radius: Ui.radius(16, AppTheme.radius)
                            color: "transparent"
                            border.width: 2
                            border.color: AppTheme.accent
                        }
                    }
                    contentItem: Label {
                        id: pillLabel
                        text: providerPill.providerTitle
                        color: providerPill.selected ? AppTheme.accentInk : AppTheme.ink2
                        font.pixelSize: 12
                        font.weight: providerPill.selected ? Font.DemiBold : Font.Normal
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Label {
                Layout.fillWidth: true
                text: qsTr("Your %1 API key").arg(chooser.selectedProviderName)
                color: AppTheme.ink1
                font.pixelSize: 12
                font.weight: Font.Medium
            }
            AbstractButton {
                id: revealKeyBtn
                visible: keyField.text.length > 0
                implicitHeight: 20
                implicitWidth: revealLabel.implicitWidth + 8
                hoverEnabled: true
                focusPolicy: Qt.TabFocus
                Accessible.role: Accessible.Button
                Accessible.name: chooser.showKey ? qsTr("Hide API key") : qsTr("Show API key")
                onClicked: chooser.showKey = !chooser.showKey
                HoverHandler { cursorShape: Qt.PointingHandCursor }
                background: Rectangle {
                    radius: Ui.radius(4, AppTheme.radius)
                    color: revealKeyBtn.hovered ? AppTheme.fillHover : "transparent"
                }
                contentItem: Label {
                    id: revealLabel
                    text: chooser.showKey ? qsTr("Hide") : qsTr("Show")
                    color: AppTheme.ink3
                    font.pixelSize: 11
                    font.weight: Font.Medium
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }
            }
        }

        TextField {
            id: keyField
            Layout.fillWidth: true
            Layout.preferredHeight: 34
            echoMode: chooser.showKey ? TextInput.Normal : TextInput.Password
            placeholderText: qsTr("Paste it here")
            Accessible.role: Accessible.EditableText
            Accessible.name: qsTr("%1 API key").arg(chooser.selectedProviderName)
            onTextEdited: chooser.keyError = ""
            Keys.onReturnPressed: (event) => { if (connectBtn.enabled) connectBtn.clicked() }
            Keys.onEnterPressed: (event) => { if (connectBtn.enabled) connectBtn.clicked() }
        }

        Label {
            id: keyHelpLabel
            Layout.fillWidth: true
            textFormat: Text.StyledText
            text: {
                const url = chooser.selectedConsoleUrl
                const host = chooser.selectedConsoleHost
                const link = url !== "" ? ("<a href=\"" + url + "\">" + host + "</a>") : ""
                if (AppAi.unlimitedBudget) {
                    return link !== ""
                        ? qsTr("Kept in the system keyring. No monthly cap is set; change it in Settings. Get a key at %1.").arg(link)
                        : qsTr("Kept in the system keyring. No monthly cap is set; change it in Settings.")
                }
                if (AppAi.budget <= 0) {
                    return link !== ""
                        ? qsTr("Kept in the system keyring. Cloud spending is paused ($0); change it in Settings. Get a key at %1.").arg(link)
                        : qsTr("Kept in the system keyring. Cloud spending is paused ($0); change it in Settings.")
                }
                const cap = Number(AppAi.budget).toLocaleCurrencyString(Qt.locale("en_US"), "$")
                return link !== ""
                    ? qsTr("Kept in the system keyring. Monthly budget: %1, change it in Settings. Get a key at %2.").arg(cap).arg(link)
                    : qsTr("Kept in the system keyring. Monthly budget: %1, change it in Settings.").arg(cap)
            }
            color: AppTheme.ink4
            linkColor: AppTheme.accentInk
            font.pixelSize: 11
            lineHeight: 1.4
            wrapMode: Text.Wrap
            onLinkActivated: (link) => Qt.openUrlExternally(link)
            HoverHandler { cursorShape: keyHelpLabel.hoveredLink ? Qt.PointingHandCursor : Qt.ArrowCursor }
        }

        TextButton {
            id: connectBtn
            Layout.fillWidth: true
            primary: true
            size: "large"
            text: chooser.selectedProviderChecking ? qsTr("Checking…") : qsTr("Connect")
            enabled: keyField.text.trim() !== "" && !chooser.selectedProviderChecking
            Accessible.role: Accessible.Button
            Accessible.name: qsTr("Connect %1").arg(chooser.selectedProviderName)
            onClicked: {
                chooser.keyError = ""
                AppAi.cloudProvider = chooser.selectedProviderId
                AppAi.setKeyFor(chooser.selectedProviderId, keyField.text.trim())
            }
        }

        RowLayout {
            id: checkingRow
            Layout.fillWidth: true
            visible: chooser.selectedProviderChecking
            spacing: 8
            BusyIndicator { running: checkingRow.visible; implicitWidth: 16; implicitHeight: 16 }
            Label {
                Layout.fillWidth: true
                text: qsTr("Checking your key with %1…").arg(chooser.selectedProviderName)
                color: AppTheme.ink3
                font.pixelSize: 12
                wrapMode: Text.Wrap
            }
        }

        Rectangle {
            Layout.fillWidth: true
            visible: !chooser.selectedProviderChecking && chooser.keyError !== ""
            implicitHeight: keyErrLabel.implicitHeight + 16
            radius: Ui.radius(8, AppTheme.radius)
            color: Ui.tint(AppTheme.danger, 0.08)
            border.width: 1
            border.color: Ui.tint(AppTheme.danger, 0.25)
            Label {
                id: keyErrLabel
                anchors.fill: parent
                anchors.margins: 8
                text: chooser.keyError
                color: AppTheme.danger
                font.pixelSize: 12
                wrapMode: Text.Wrap
                lineHeight: 1.4
            }
        }
    }

    // --- Step 2: This computer (numbered 2-step checklist) -----------------
    ColumnLayout {
        visible: chooser.pick === "local"
        Layout.fillWidth: true
        Layout.topMargin: 4
        spacing: 10

        RowLayout {
            Layout.fillWidth: true
            spacing: 10
            Rectangle {
                Layout.alignment: Qt.AlignTop
                Layout.topMargin: 1
                Layout.preferredWidth: 20
                Layout.preferredHeight: 20
                radius: 10
                color: AppLocalSetup.running ? AppTheme.positiveSoft : Ui.tint(AppTheme.ink1, 0.10)
                Glyph {
                    visible: AppLocalSetup.running
                    anchors.centerIn: parent
                    width: 11
                    height: 11
                    stroke: 2.5
                    path: Icons.check
                    color: AppTheme.positive
                }
                Label {
                    visible: !AppLocalSetup.running
                    anchors.centerIn: parent
                    text: "1"
                    color: AppTheme.ink1
                    font.pixelSize: 11
                    font.weight: Font.DemiBold
                }
            }
            Label {
                Layout.fillWidth: true
                text: AppLocalSetup.running
                      ? qsTr("Ollama is running on this computer.")
                      : AppLocalSetup.canAutoInstall
                      ? (AppLocalSetup.installed
                         ? qsTr("Start Ollama. A terminal opens and asks for your password; Clothbound never sees it.")
                         : qsTr("Install Ollama. A terminal opens and asks for your password; Clothbound never sees it."))
                      : (AppLocalSetup.inFlatpak
                         ? qsTr("Install and start Ollama on your computer, then check again.")
                         : AppLocalSetup.installed
                         ? qsTr("Start Ollama in a terminal, then check again.")
                         : qsTr("Install and start Ollama in a terminal, then check again."))
                color: AppLocalSetup.running ? AppTheme.ink3 : AppTheme.ink2
                font.pixelSize: 13
                wrapMode: Text.Wrap
                lineHeight: 1.45
            }
        }

        // Calm guided terminal command card when automatic terminal install is unavailable.
        Rectangle {
            Layout.fillWidth: true
            visible: !AppLocalSetup.canAutoInstall && !AppLocalSetup.running
            implicitHeight: guidedCol.implicitHeight + 20
            radius: Ui.radius(9, AppTheme.radius)
            color: Ui.tint(AppTheme.ink1, 0.04)
            border.width: 1
            border.color: AppTheme.hairline

            ColumnLayout {
                id: guidedCol
                anchors.fill: parent
                anchors.margins: 10
                spacing: 8

                Label {
                    Layout.fillWidth: true
                    text: AppLocalSetup.installed
                          ? qsTr("Run this command in a terminal to start Ollama:")
                          : qsTr("Run this command in a terminal to install and start Ollama:")
                    color: AppTheme.ink3
                    font.pixelSize: 12
                    wrapMode: Text.Wrap
                    lineHeight: 1.4
                }
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: installCmdEdit.implicitHeight + 14
                    radius: Ui.radius(6, AppTheme.radius)
                    color: AppTheme.drawer
                    border.width: 1
                    border.color: AppTheme.hairline
                    TextEdit {
                        id: installCmdEdit
                        anchors.fill: parent
                        anchors.margins: 7
                        readOnly: true
                        selectByMouse: true
                        wrapMode: Text.WrapAnywhere
                        text: AppLocalSetup.installCommand
                        color: AppTheme.ink1
                        selectionColor: AppTheme.accentSoft
                        font.family: "monospace"
                        font.pixelSize: 11
                        Accessible.role: Accessible.EditableText
                        Accessible.name: qsTr("Ollama install command")
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    TextButton {
                        size: "compact"
                        text: chooser.commandCopied ? qsTr("Copied ✓") : qsTr("Copy")
                        Accessible.role: Accessible.Button
                        Accessible.name: qsTr("Copy Ollama install command")
                        onClicked: {
                            AppReader.copyText(AppLocalSetup.installCommand)
                            chooser.commandCopied = true
                            commandCopiedTimer.restart()
                            chooser.toastMessage(qsTr("Copied"))
                        }
                    }
                    TextButton {
                        Layout.fillWidth: true
                        size: "compact"
                        primary: true
                        text: qsTr("Check again")
                        Accessible.role: Accessible.Button
                        Accessible.name: qsTr("Check again for Ollama")
                        onClicked: AppLocalSetup.refresh()
                    }
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 10
            Rectangle {
                Layout.alignment: Qt.AlignTop
                Layout.topMargin: 1
                Layout.preferredWidth: 20
                Layout.preferredHeight: 20
                radius: 10
                color: chooser.haveModel ? AppTheme.positiveSoft : Ui.tint(AppTheme.ink1, 0.10)
                Glyph {
                    visible: chooser.haveModel
                    anchors.centerIn: parent
                    width: 11
                    height: 11
                    stroke: 2.5
                    path: Icons.check
                    color: AppTheme.positive
                }
                Label {
                    visible: !chooser.haveModel
                    anchors.centerIn: parent
                    text: "2"
                    color: AppTheme.ink1
                    font.pixelSize: 11
                    font.weight: Font.DemiBold
                }
            }
            Label {
                Layout.fillWidth: true
                text: chooser.haveModel
                      ? qsTr("%1 is already installed on this computer.").arg(String(AppLocalSetup.textModel.title || ""))
                      : qsTr("Download %1, chosen for this computer%2")
                            .arg(String(AppLocalSetup.textModel.title || ""))
                            .arg(chooser.downloadSize !== "" ? " · " + chooser.downloadSize : "")
                color: AppTheme.ink2
                font.pixelSize: 13
                wrapMode: Text.Wrap
                lineHeight: 1.45
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            visible: AppLocalSetup.pulling
            spacing: 4
            ProgressBar {
                Layout.fillWidth: true
                value: AppLocalSetup.progress
                Accessible.role: Accessible.ProgressBar
                Accessible.name: qsTr("Model download progress")
            }
            Label {
                Layout.alignment: Qt.AlignRight
                text: qsTr("%1%").arg(Math.round(AppLocalSetup.progress * 100))
                color: AppTheme.ink4
                font.pixelSize: 11
            }
        }

        Label {
            Layout.fillWidth: true
            visible: AppLocalSetup.waiting || AppLocalSetup.status !== "" || AppLocalSetup.problem !== ""
            text: AppLocalSetup.problem !== "" ? AppLocalSetup.problem
                : AppLocalSetup.status !== "" ? AppLocalSetup.status
                : qsTr("Finish in the terminal, and Clothbound carries on by itself.")
            color: AppLocalSetup.problem !== "" ? AppTheme.danger : AppTheme.ink3
            font.pixelSize: 12
            wrapMode: Text.Wrap
        }

        RowLayout {
            Layout.fillWidth: true
            visible: AppLocalSetup.running || AppLocalSetup.canAutoInstall || AppLocalSetup.waiting || AppLocalSetup.pulling
            spacing: 8
            TextButton {
                Layout.fillWidth: true
                visible: AppLocalSetup.running || AppLocalSetup.canAutoInstall
                primary: true
                size: "large"
                enabled: !AppLocalSetup.waiting && !AppLocalSetup.pulling
                text: AppLocalSetup.running
                      ? (chooser.haveModel ? qsTr("Use %1").arg(String(AppLocalSetup.textModel.title || ""))
                                           : qsTr("Download %1").arg(String(AppLocalSetup.textModel.title || "")))
                      : AppLocalSetup.installed ? qsTr("Start Ollama") : qsTr("Set up this computer")
                Accessible.role: Accessible.Button
                onClicked: AppLocalSetup.running
                           ? (chooser.haveModel ? AppLocalSetup.useExisting() : AppLocalSetup.download())
                           : AppLocalSetup.install()
            }
            TextButton {
                visible: AppLocalSetup.waiting || AppLocalSetup.pulling
                size: "large"
                text: AppLocalSetup.pulling ? qsTr("Stop") : qsTr("Cancel")
                Accessible.role: Accessible.Button
                onClicked: AppLocalSetup.cancel()
            }
        }
    }

    // --- Step 3: Not now ---------------------------------------------------
    ColumnLayout {
        visible: chooser.pick === "later"
        Layout.fillWidth: true
        Layout.topMargin: 4
        spacing: 10
        Label {
            Layout.fillWidth: true
            text: qsTr("Define still works without a model, from the dictionary on this computer. Everything else in Clothbound is unchanged.")
            color: AppTheme.ink2
            font.pixelSize: 13
            wrapMode: Text.Wrap
            lineHeight: 1.5
        }
        TextButton {
            Layout.fillWidth: true
            size: "large"
            text: qsTr("Back to the book")
            Accessible.role: Accessible.Button
            onClicked: chooser.notNow()
        }
    }

    Component.onCompleted: {
        chooser.pick = chooser.localOffered ? "local" : "cloud"
        AppLocalSetup.refresh()
    }
}
