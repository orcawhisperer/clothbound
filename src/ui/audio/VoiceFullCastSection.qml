import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ClothboundCore
import "../components"

import "../components/Icons.js" as Icons
import "../components/Ui.js" as Ui

// Opt-in Full-Cast narration section (shown when Labs fullCast is enabled and
// AppCast.available is true), plus companion Labs Voice Designer & PreviewButton
// inline components shared with VoicePanel.
Rectangle {
    id: section

    property int castRev: 0

    Connections {
        target: AppCast
        function onChanged() { section.castRev++ }
    }

    readonly property var voiceChoices: {
        void(section.castRev)
        void(AppNarration.voice)
        return AppCast.available ? AppCast.choices() : []
    }

    readonly property var choiceLabels: {
        const list = section.voiceChoices
        const out = []
        for (let i = 0; i < list.length; ++i) {
            const c = list[i]
            const name = String(c.name || c.id || "")
            const g = c.gender === "female" ? qsTr("Female")
                    : c.gender === "male" ? qsTr("Male") : ""
            out.push(g !== "" ? (name + " · " + g) : name)
        }
        return out
    }

    function choiceIndexFor(voiceId: string): int {
        const list = section.voiceChoices
        for (let i = 0; i < list.length; ++i) {
            if (String(list[i].id || "") === voiceId)
                return i
        }
        return -1
    }

    readonly property var memberRows: {
        const members = AppCast.members || []
        const choices = section.voiceChoices
        const labels = section.choiceLabels
        const out = []
        for (let i = 0; i < members.length; ++i) {
            const m = members[i]
            const vId = String(m.voice || "")
            out.push({
                speaker: String(m.speaker || ""),
                lines: Number(m.lines || 0),
                choiceLabels: labels,
                choiceIndex: section.choiceIndexFor(vId),
                choices: choices
            })
        }
        return out
    }

    function assignVoiceAt(speaker: string, idx: int) {
        const list = section.voiceChoices
        if (idx >= 0 && idx < list.length)
            AppCast.setVoice(speaker, String(list[idx].id || ""))
    }

    // Plays a voice preview; a second press stops it.
    component PreviewButton: AbstractButton {
        id: listen
        property string voiceId: ""
        property string disabledTip: ""
        signal previewRequested(string voiceId)

        readonly property bool playing: listen.voiceId !== "" && AppVoices.previewing === listen.voiceId
        implicitWidth: 30
        implicitHeight: 30
        hoverEnabled: true
        focusPolicy: Qt.TabFocus
        opacity: listen.enabled ? 1.0 : 0.38
        Accessible.role: Accessible.Button
        Accessible.name: listen.playing ? qsTr("Stop preview") : qsTr("Preview")
        background: Rectangle {
            radius: 15
            color: listen.playing ? AppTheme.accentSoft
                 : listen.enabled && listen.pressed ? AppTheme.fillPressed
                 : listen.enabled && listen.hovered ? AppTheme.fillHover : AppTheme.fill
            border.width: listen.playing ? 1 : 0
            border.color: Ui.tint(AppTheme.accent, 0.48)
            Behavior on color { enabled: !AppTheme.reducedMotion; ColorAnimation { duration: 100 } }
            Rectangle {
                anchors.fill: parent
                anchors.margins: -2
                visible: listen.visualFocus
                radius: 17
                color: "transparent"
                border.width: 2
                border.color: AppTheme.accent
            }
        }
        contentItem: Item {
            Glyph {
                anchors.centerIn: parent
                anchors.horizontalCenterOffset: listen.playing ? 0 : 1
                width: 12
                height: 12
                visible: !(listen.playing && AppVoices.previewBuffering)
                path: listen.playing ? Icons.pauseSolid : Icons.playSolid
                filled: true
                color: listen.playing ? AppTheme.accentInk : AppTheme.ink1
            }
            BusyIndicator {
                id: listenSpinner
                anchors.centerIn: parent
                implicitWidth: 20
                implicitHeight: 20
                visible: listen.playing && AppVoices.previewBuffering
                running: listenSpinner.visible
            }
        }
        onClicked: listen.previewRequested(listen.voiceId)
        HoverHandler { cursorShape: listen.enabled ? Qt.PointingHandCursor : Qt.ArrowCursor }
        ToolTip.visible: listen.hovered
        ToolTip.text: !listen.enabled && listen.disabledTip !== "" ? listen.disabledTip
                    : listen.playing ? qsTr("Stop preview") : qsTr("Hear it read this page")
        ToolTip.delay: 500
    }

    // "+ Design a narrator…" entry that expands into the editable AI Casting card (Labs).
    component DesignNarratorEntry: Item {
        id: entry
        property bool keyboardHighlighted: false
        property bool useAfterSave: false
        property string draftName: ""
        property string draftDescription: ""
        property string draftGender: ""
        property string draftLanguage: ""

        signal chooseVoiceRequested(string voiceId, string displayName)

        readonly property string providerName: {
            const list = AppAi.cloudVoiceProviders || []
            const cur = AppAi.cloudVoiceProvider
            for (let i = 0; i < list.length; ++i)
                if (list[i].id === cur) return String(list[i].name || "")
            return cur === "openai" ? "OpenAI" : cur === "elevenlabs" ? "ElevenLabs" : "Gemini"
        }

        readonly property var accentChoices: [
            { code: "en-US", label: "English (US) · en-US" }, { code: "en-GB", label: "English (UK) · en-GB" },
            { code: "en-AU", label: "English (Australia) · en-AU" }, { code: "en-IE", label: "English (Ireland) · en-IE" },
            { code: "en-IN", label: "English (India) · en-IN" }, { code: "en-CA", label: "English (Canada) · en-CA" },
            { code: "fr-FR", label: "Français (France) · fr-FR" }, { code: "fr-CA", label: "Français (Canada) · fr-CA" },
            { code: "de-DE", label: "Deutsch · de-DE" }, { code: "es-ES", label: "Español (España) · es-ES" },
            { code: "es-MX", label: "Español (México) · es-MX" }, { code: "it-IT", label: "Italiano · it-IT" },
            { code: "pt-BR", label: "Português (Brasil) · pt-BR" }, { code: "pt-PT", label: "Português (Portugal) · pt-PT" },
            { code: "nl-NL", label: "Nederlands · nl-NL" }, { code: "pl-PL", label: "Polski · pl-PL" },
            { code: "ru-RU", label: "Русский · ru-RU" }, { code: "ja-JP", label: "日本語 · ja-JP" },
            { code: "zh-CN", label: "中文 · zh-CN" }, { code: "ko-KR", label: "한국어 · ko-KR" }
        ]

        function syncProposal() {
            if (AppVoices.casting === "proposed") {
                entry.draftName = String(AppVoices.proposal.name || "")
                entry.draftDescription = String(AppVoices.proposal.description || "")
                entry.draftGender = String(AppVoices.proposal.gender || "")
                entry.draftLanguage = String(AppVoices.proposal.language || "")
            }
        }

        Component.onCompleted: entry.syncProposal()

        Connections {
            target: AppVoices
            function onCastingChanged() {
                entry.syncProposal()
                if (AppVoices.casting === "designed" && entry.useAfterSave) {
                    entry.useAfterSave = false
                    const vid = String(AppVoices.designed.id || "")
                    const vname = String(AppVoices.designed.title || AppVoices.designed.name || "")
                    if (vid !== "")
                        entry.chooseVoiceRequested(vid, vname)
                } else if (AppVoices.casting !== "saving" && AppVoices.casting !== "designed") {
                    entry.useAfterSave = false
                }
            }
        }

        implicitHeight: AppVoices.casting === "" ? designRow.implicitHeight : castingCard.implicitHeight + 8

        AbstractButton {
            id: designRow
            visible: AppVoices.casting === ""
            anchors.left: parent.left
            anchors.right: parent.right
            implicitHeight: 52
            hoverEnabled: true
            focusPolicy: Qt.TabFocus
            Accessible.role: Accessible.Button
            Accessible.name: qsTr("Design a narrator")
            onClicked: AppVoices.cast(AppReader.passageFrom(AppReader.chapter, 4000))
            background: Rectangle {
                radius: Ui.radius(10, AppTheme.radius)
                color: entry.keyboardHighlighted || designRow.pressed ? Ui.tint(AppTheme.ink1, 0.06)
                     : designRow.hovered ? Ui.tint(AppTheme.ink1, 0.04) : "transparent"
                border.width: entry.keyboardHighlighted ? 1.5 : 0
                border.color: Ui.tint(AppTheme.accent, 0.65)
                Rectangle {
                    anchors.fill: parent
                    anchors.margins: -2
                    visible: designRow.visualFocus
                    radius: Ui.radius(12, AppTheme.radius)
                    color: "transparent"
                    border.width: 2
                    border.color: AppTheme.accent
                }
            }
            contentItem: RowLayout {
                spacing: 12
                Rectangle {
                    Layout.leftMargin: 10
                    Layout.preferredWidth: 34
                    Layout.preferredHeight: 34
                    Layout.alignment: Qt.AlignVCenter
                    radius: 17
                    color: "#4A5A6B"
                    Label {
                        anchors.centerIn: parent
                        text: "+"
                        color: "#F2F2F3"
                        font.pixelSize: 16
                        font.weight: Font.DemiBold
                    }
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.alignment: Qt.AlignVCenter
                    spacing: 2
                    Label {
                        text: qsTr("Design a narrator…")
                        color: AppTheme.ink1
                        font.pixelSize: 13
                        font.weight: Font.DemiBold
                    }
                    Label {
                        text: AppAi.cloudVoiceProvider === "elevenlabs"
                              ? qsTr("Describe a voice and audition 3 previews before saving")
                              : AppAi.cloudVoiceProvider === "openai"
                                ? qsTr("Describe a custom voice persona for %1").arg(entry.providerName)
                                : qsTr("Describe a voice for this book · about 3¢")
                        color: AppTheme.ink4
                        font.pixelSize: 12
                    }
                }
                Item { Layout.preferredWidth: 58; Layout.rightMargin: 10 }
            }
        }

        Rectangle {
            id: castingCard
            visible: AppVoices.casting !== ""
            anchors.left: parent.left
            anchors.right: parent.right
            y: 4
            radius: Ui.radius(10, AppTheme.radius)
            color: AppTheme.accentSoft
            border.width: 1
            border.color: Ui.tint(AppTheme.accent, 0.28)
            implicitHeight: castingCol.implicitHeight + 24

            ColumnLayout {
                id: castingCol
                x: 14
                y: 12
                width: castingCard.width - 28
                spacing: 8

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    Glyph { Layout.preferredWidth: 16; Layout.preferredHeight: 16; path: Icons.sparkle; color: AppTheme.accentInk }
                    Label {
                        Layout.fillWidth: true
                        text: AppVoices.casting === "designed" ? String(AppVoices.designed.name || "")
                            : AppVoices.casting === "previewing"
                              ? (entry.draftName !== "" ? qsTr("Choose a preview · %1").arg(entry.draftName) : qsTr("Choose a voice preview"))
                            : qsTr("Design a narrator")
                        color: AppTheme.ink1
                        font.pixelSize: 13
                        font.weight: Font.DemiBold
                        elide: Text.ElideRight
                    }
                    PreviewButton {
                        id: designedPreviewBtn
                        visible: AppVoices.casting === "designed"
                        voiceId: String(AppVoices.designed.id || "")
                        onPreviewRequested: (vid) => {
                            if (AppVoices.previewing === vid)
                                AppVoices.stopPreview()
                            else
                                AppVoices.playSample()
                        }
                    }
                    IconButton {
                        implicitWidth: 26
                        implicitHeight: 26
                        glyph: Icons.close
                        tone: AppTheme.ink3
                        tip: qsTr("Cancel")
                        onClicked: AppVoices.resetCasting()
                    }
                }

                RowLayout {
                    visible: AppVoices.casting === "thinking" || AppVoices.casting === "designing" || AppVoices.casting === "saving"
                    spacing: 10
                    BusyIndicator {
                        implicitWidth: 22
                        implicitHeight: 22
                        running: AppVoices.casting === "thinking" || AppVoices.casting === "designing" || AppVoices.casting === "saving"
                    }
                    Label {
                        Layout.fillWidth: true
                        text: AppVoices.casting === "thinking" ? qsTr("Reading the book…")
                            : AppVoices.casting === "saving" ? qsTr("Saving voice to %1…").arg(entry.providerName)
                            : qsTr("Designing “%1” with %2…").arg(entry.draftName).arg(entry.providerName)
                        color: AppTheme.ink3
                        font.pixelSize: 12
                        wrapMode: Text.Wrap
                    }
                }

                RowLayout {
                    visible: AppVoices.casting === "proposed"
                    Layout.fillWidth: true
                    spacing: 8
                    TextField {
                        id: draftNameField
                        Layout.fillWidth: true
                        text: entry.draftName
                        placeholderText: qsTr("Name")
                        font.pixelSize: 13
                        Accessible.name: qsTr("Narrator name")
                        onTextEdited: entry.draftName = draftNameField.text
                    }
                    Segmented {
                        compact: true
                        model: [
                            { value: "female", label: qsTr("Female") },
                            { value: "male", label: qsTr("Male") }
                        ]
                        current: entry.draftGender
                        onActivated: (v) => entry.draftGender = String(v)
                    }
                }

                TextArea {
                    id: draftDescArea
                    Layout.fillWidth: true
                    visible: AppVoices.casting === "proposed"
                    text: entry.draftDescription
                    placeholderText: qsTr("How the voice sounds")
                    wrapMode: TextArea.Wrap
                    font.pixelSize: 13
                    Accessible.name: qsTr("Voice description")
                    onTextChanged: if (draftDescArea.activeFocus) entry.draftDescription = draftDescArea.text
                }

                RowLayout {
                    Layout.fillWidth: true
                    visible: AppVoices.casting === "proposed"
                    spacing: 8
                    ComboBox {
                        id: accentCombo
                        Layout.fillWidth: true
                        Accessible.role: Accessible.ComboBox
                        Accessible.name: qsTr("Voice accent")
                        readonly property var options: {
                            const list = entry.accentChoices.slice()
                            const cur = entry.draftLanguage.trim()
                            if (cur !== "" && !list.some(o => o.code.toLowerCase() === cur.toLowerCase()))
                                list.unshift({ code: cur, label: cur })
                            return list
                        }
                        model: accentCombo.options.map(o => o.label)
                        currentIndex: {
                            const cur = entry.draftLanguage.trim().toLowerCase()
                            const idx = accentCombo.options.findIndex(o => o.code.toLowerCase() === cur)
                            return idx >= 0 ? idx : 0
                        }
                        onActivated: (index) => {
                            if (index >= 0 && index < accentCombo.options.length)
                                entry.draftLanguage = String(accentCombo.options[index].code)
                        }
                    }
                    TextField {
                        id: draftLangField
                        Layout.preferredWidth: 88
                        text: entry.draftLanguage
                        placeholderText: "en-GB"
                        font.pixelSize: 13
                        Accessible.name: qsTr("Language tag")
                        onTextEdited: entry.draftLanguage = draftLangField.text
                    }
                }

                RowLayout {
                    visible: AppVoices.casting === "proposed"
                    spacing: 8
                    TextButton {
                        primary: true
                        text: qsTr("Design this voice")
                        enabled: entry.draftDescription.trim() !== ""
                        onClicked: AppVoices.design({
                            name: entry.draftName,
                            description: entry.draftDescription,
                            gender: entry.draftGender,
                            language: entry.draftLanguage.trim()
                        })
                    }
                    TextButton {
                        text: qsTr("Suggest another")
                        onClicked: AppVoices.cast(AppReader.passageFrom(AppReader.chapter, 4000))
                    }
                }

                Label {
                    Layout.fillWidth: true
                    visible: AppVoices.casting === "previewing"
                    text: qsTr("Audition previews without using a voice slot, then save your favorite to %1.").arg(entry.providerName)
                    color: AppTheme.ink3
                    font.pixelSize: 12
                    wrapMode: Text.Wrap
                }

                Flow {
                    Layout.fillWidth: true
                    visible: AppVoices.casting === "previewing"
                    spacing: 8
                    Repeater {
                        model: AppVoices.designPreviews
                        delegate: AbstractButton {
                            id: previewOpt
                            required property var modelData
                            readonly property int optIndex: Number(previewOpt.modelData.index)
                            readonly property bool selected: AppVoices.selectedDesignPreview === previewOpt.optIndex
                            readonly property bool playing: AppVoices.previewing === ("design-preview:" + previewOpt.optIndex)
                            readonly property string durText: Number(previewOpt.modelData.durationSecs || 0) > 0
                                ? qsTr("%1s").arg(Number(previewOpt.modelData.durationSecs).toLocaleString(Qt.locale(), 'f', 1)) : ""
                            hoverEnabled: true; focusPolicy: Qt.TabFocus
                            implicitHeight: 30; implicitWidth: optRow.implicitWidth + 20
                            Accessible.role: Accessible.RadioButton
                            Accessible.checked: previewOpt.selected
                            Accessible.name: String(previewOpt.modelData.label || qsTr("Preview %1").arg(previewOpt.optIndex + 1))
                                             + (previewOpt.durText !== "" ? (", " + previewOpt.durText) : "")
                            HoverHandler { cursorShape: Qt.PointingHandCursor }
                            onClicked: {
                                if (previewOpt.selected && previewOpt.playing)
                                    AppVoices.stopPreview()
                                else
                                    AppVoices.previewDesignOption(previewOpt.optIndex)
                            }
                            background: Rectangle {
                                radius: Ui.radius(7, AppTheme.radius)
                                color: previewOpt.selected ? Ui.tint(AppTheme.accent, 0.16)
                                     : previewOpt.pressed ? AppTheme.fillPressed
                                     : previewOpt.hovered ? AppTheme.fillHover : AppTheme.fill
                                border.width: previewOpt.selected ? 1.5 : 1
                                border.color: previewOpt.selected ? Ui.tint(AppTheme.accent, 0.72) : AppTheme.hairline
                                Behavior on color { enabled: !AppTheme.reducedMotion; ColorAnimation { duration: 100 } }
                                Rectangle {
                                    anchors.fill: parent; anchors.margins: -2; visible: previewOpt.visualFocus
                                    radius: Ui.radius(9, AppTheme.radius); color: "transparent"; border.width: 2; border.color: AppTheme.accent
                                }
                            }
                            contentItem: Item {
                                Row {
                                    id: optRow; anchors.centerIn: parent; spacing: 6
                                    Glyph {
                                        anchors.verticalCenter: parent.verticalCenter; width: 10; height: 10; filled: true
                                        path: previewOpt.playing ? Icons.pauseSolid : Icons.playSolid
                                        color: previewOpt.selected ? AppTheme.accentInk : AppTheme.ink2
                                    }
                                    Label {
                                        anchors.verticalCenter: parent.verticalCenter
                                        text: String(previewOpt.modelData.label || qsTr("Preview %1").arg(previewOpt.optIndex + 1))
                                        color: previewOpt.selected ? AppTheme.accentInk : AppTheme.ink1
                                        font.pixelSize: 12; font.weight: previewOpt.selected ? Font.DemiBold : Font.Medium
                                    }
                                    Rectangle {
                                        visible: previewOpt.durText !== ""; anchors.verticalCenter: parent.verticalCenter
                                        implicitWidth: durLbl.implicitWidth + 10; implicitHeight: 17; radius: 8
                                        color: previewOpt.selected ? Ui.tint(AppTheme.accent, 0.18) : Ui.tint(AppTheme.ink1, 0.08)
                                        Label {
                                            id: durLbl; anchors.centerIn: parent; text: previewOpt.durText
                                            color: previewOpt.selected ? AppTheme.accentInk : AppTheme.ink3
                                            font.pixelSize: 10; font.weight: Font.Medium; font.features: ({ "tnum": 1 })
                                        }
                                    }
                                }
                            }
                        }
                    }
                }

                RowLayout {
                    visible: AppVoices.casting === "previewing"
                    spacing: 8
                    TextButton {
                        primary: true
                        text: qsTr("Save & use voice")
                        enabled: AppVoices.selectedDesignPreview >= 0 && AppVoices.designPreviews.length > 0
                        Accessible.role: Accessible.Button; Accessible.name: qsTr("Save and use selected voice preview")
                        onClicked: {
                            entry.useAfterSave = true
                            AppVoices.acceptDesignPreview(AppVoices.selectedDesignPreview)
                        }
                    }
                    TextButton {
                        text: qsTr("Try another")
                        Accessible.role: Accessible.Button; Accessible.name: qsTr("Try another voice description")
                        onClicked: AppVoices.revise()
                    }
                    TextButton {
                        ghost: true
                        text: qsTr("Cancel")
                        Accessible.role: Accessible.Button; Accessible.name: qsTr("Cancel voice design")
                        onClicked: AppVoices.resetCasting()
                    }
                }

                Label {
                    Layout.fillWidth: true
                    visible: AppVoices.casting === "designed"
                    text: String(AppVoices.designed.summary || "")
                    color: AppTheme.ink3
                    font.pixelSize: 12
                    wrapMode: Text.Wrap
                    maximumLineCount: 3
                    elide: Text.ElideRight
                }
                RowLayout {
                    visible: AppVoices.casting === "designed"
                    spacing: 8
                    TextButton {
                        primary: true
                        text: AppNarration.voice === String(AppVoices.designed.id || "") ? qsTr("Reading the book") : qsTr("Use this voice")
                        enabled: AppNarration.voice !== String(AppVoices.designed.id || "")
                        onClicked: entry.chooseVoiceRequested(
                            String(AppVoices.designed.id || ""),
                            String(AppVoices.designed.title || AppVoices.designed.name || "")
                        )
                    }
                    TextButton {
                        text: qsTr("Try again")
                        onClicked: AppVoices.design({
                            name: entry.draftName,
                            description: entry.draftDescription,
                            gender: entry.draftGender,
                            language: entry.draftLanguage.trim()
                        })
                    }
                    TextButton {
                        text: qsTr("Change it")
                        onClicked: AppVoices.revise()
                    }
                }

                Label {
                    Layout.fillWidth: true
                    visible: AppVoices.casting === "failed"
                    text: AppVoices.castingProblem
                    color: AppTheme.cloudInk
                    font.pixelSize: 12
                    wrapMode: Text.Wrap
                }
                TextButton {
                    visible: AppVoices.casting === "failed"
                    text: qsTr("Try again")
                    onClicked: AppVoices.cast(AppReader.passageFrom(AppReader.chapter, 4000))
                }
            }
        }
    }

    radius: Ui.radius(10, AppTheme.radius)
    color: AppTheme.fill
    border.width: 1
    border.color: AppTheme.hairline
    implicitHeight: sectionCol.implicitHeight + 20
    Accessible.role: Accessible.Pane
    Accessible.name: qsTr("Full-cast narration")

    ColumnLayout {
        id: sectionCol
        x: 14
        y: 10
        width: section.width - 28
        spacing: 8

        RowLayout {
            Layout.fillWidth: true
            spacing: 10

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 1

                RowLayout {
                    spacing: 6
                    Label {
                        text: qsTr("Full-cast narration")
                        color: AppTheme.ink1
                        font.pixelSize: 13
                        font.weight: Font.DemiBold
                    }
                    Rectangle {
                        implicitWidth: labsTag.implicitWidth + 10
                        implicitHeight: 16
                        radius: 8
                        color: AppTheme.accentSoft
                        Label {
                            id: labsTag
                            anchors.centerIn: parent
                            text: qsTr("Labs")
                            color: AppTheme.accentInk
                            font.pixelSize: 10
                            font.weight: Font.DemiBold
                        }
                    }
                }
                Label {
                    Layout.fillWidth: true
                    text: qsTr("Assign distinct voices to characters as they speak.")
                    color: AppTheme.ink4
                    font.pixelSize: 12
                    elide: Text.ElideRight
                }
            }

            Switch {
                id: castToggle
                checked: AppCast.enabled
                Accessible.role: Accessible.CheckBox
                Accessible.name: qsTr("Enable full-cast narration")
                onToggled: AppCast.enabled = castToggle.checked
            }
        }

        Label {
            visible: AppCast.enabled && AppCast.members.length === 0
            Layout.fillWidth: true
            text: qsTr("Characters appear here as you listen to dialogue.")
            color: AppTheme.ink3
            font.pixelSize: 12
            wrapMode: Text.Wrap
        }

        Flickable {
            id: castListFlick
            visible: AppCast.enabled && AppCast.members.length > 0
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(136, castRowsCol.implicitHeight)
            contentWidth: castListFlick.width
            contentHeight: castRowsCol.implicitHeight
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

            ColumnLayout {
                id: castRowsCol
                width: castListFlick.width
                spacing: 6

                Repeater {
                    model: section.memberRows
                    delegate: RowLayout {
                        id: memberRow
                        required property var modelData
                        required property int index
                        Layout.fillWidth: true
                        spacing: 8

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 0
                            Label {
                                Layout.fillWidth: true
                                text: String(memberRow.modelData.speaker || "")
                                color: AppTheme.ink1
                                font.pixelSize: 12
                                font.weight: Font.Medium
                                elide: Text.ElideRight
                            }
                            Label {
                                Layout.fillWidth: true
                                text: qsTr("%n lines", "", Number(memberRow.modelData.lines || 0))
                                color: AppTheme.ink4
                                font.pixelSize: 11
                                font.features: ({ "tnum": 1 })
                            }
                        }

                        ComboBox {
                            id: charVoiceCombo
                            Layout.preferredWidth: 190
                            implicitHeight: 28
                            font.pixelSize: 12
                            model: memberRow.modelData.choiceLabels
                            currentIndex: Number(memberRow.modelData.choiceIndex)
                            Accessible.role: Accessible.ComboBox
                            Accessible.name: qsTr("Voice for %1").arg(String(memberRow.modelData.speaker || ""))
                            onActivated: (idx) => {
                                const list = memberRow.modelData.choices || []
                                if (idx >= 0 && idx < list.length)
                                    AppCast.setVoice(String(memberRow.modelData.speaker || ""), String(list[idx].id || ""))
                            }
                        }
                    }
                }
            }
        }
    }
}
