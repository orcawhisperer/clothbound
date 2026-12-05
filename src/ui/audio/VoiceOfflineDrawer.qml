pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ClothboundCore
import "../components"

import "../components/Format.js" as Format
import "../components/Icons.js" as Icons
import "../components/Ui.js" as Ui

// Collapsible "Offline & M4B" drawer inside VoicePanel: pre-downloads narration
// clips for offline listening (This chapter / Next 5 / Whole book) with live
// duration & cost estimates, progress, Pause/Resume/Cancel, and Flatpak-safe
// M4B audiobook export via AppPicker.chooseSaveFile + AppAudiobook.
Rectangle {
    id: drawer

    // "chapter", "next5", or "book".
    property string scope: "chapter"
    signal toastMessage(string message)

    readonly property bool hasBook: AppReader.open && AppReader.bookId > 0 && AppReader.chapterCount > 0
    readonly property int firstChapter: drawer.scope === "book" ? 0 : Math.max(0, AppReader.chapter)
    readonly property int lastChapter: {
        if (AppReader.chapterCount <= 0)
            return -1
        if (drawer.scope === "chapter")
            return Math.min(AppReader.chapterCount - 1, drawer.firstChapter)
        if (drawer.scope === "next5")
            return Math.min(AppReader.chapterCount - 1, drawer.firstChapter + 4)
        return AppReader.chapterCount - 1
    }

    readonly property bool forThisBook: drawer.hasBook && AppDownload.bookId === AppReader.bookId
    readonly property bool downloadInProgress: AppDownload.active && !AppDownload.finished
    readonly property bool downloadReadyForBook: drawer.forThisBook && AppDownload.finished
    readonly property bool canDownloadVoice: {
        void(AppVoicePacks.installedVoiceCount)
        void(AppAi.canSpeak)
        return AppAi.canSpeakWith(AppNarration.voice)
    }

    readonly property var estimate: {
        void(AppNarration.voice)
        void(AppNarration.economy)
        if (!drawer.hasBook || drawer.lastChapter < drawer.firstChapter)
            return ({ chapters: 0, minutes: 0, local: true, cost: 0 })
        return AppDownload.estimate(drawer.firstChapter, drawer.lastChapter)
    }

    function formatMinutes(minutes: real): string {
        if (minutes <= 0.4)
            return qsTr("0 min")
        return Format.duration(minutes)
    }

    function formatCost(est: var): string {
        if (!est || est.local)
            return qsTr("Free · offline")
        const cost = Number(est.cost || 0)
        if (cost < 0.01)
            return qsTr("< 1¢")
        return "$" + cost.toLocaleString(Qt.locale(), 'f', 2)
    }

    function formatEta(seconds: int): string {
        if (seconds < 0)
            return ""
        if (seconds < 60)
            return qsTr("%n s left", "", Math.max(1, seconds))
        return qsTr("~%1 left").arg(Format.duration(Math.max(1, Math.round(seconds / 60))))
    }

    function suggestedM4bName(): string {
        const raw = String(AppReader.title || "Audiobook")
        const cleaned = raw.replace(/[\/\\:*?"<>|]/g, "_").replace(/\s+/g, " ").trim()
        return (cleaned !== "" ? cleaned : "Audiobook") + ".m4b"
    }

    function savedBasename(path: string): string {
        const parts = String(path || "").split("/")
        return parts.length > 0 ? parts[parts.length - 1] : String(path || "")
    }

    Connections {
        target: AppPicker
        function onSaveFileChosen(fileUrl: url, tag: string) {
            if (tag === "export-m4b")
                AppAudiobook.save(fileUrl.toString())
        }
    }

    // Companion status & banner cards used by VoicePanel.
    component PackProgressCard: Rectangle {
        id: packCard
        signal cancelRequested()
        radius: Ui.radius(10, AppTheme.radius)
        color: AppTheme.fill
        border.width: 1
        border.color: AppTheme.hairline
        implicitHeight: packCol.implicitHeight + 18
        ColumnLayout {
            id: packCol
            x: 12; y: 9; width: packCard.width - 24; spacing: 6
            RowLayout {
                Layout.fillWidth: true; spacing: 8
                Label {
                    Layout.fillWidth: true
                    text: AppVoicePacks.progress >= 1.0 ? qsTr("Installing %1…").arg(AppVoicePacks.installing)
                        : AppVoicePacks.progress > 0 ? qsTr("Downloading %1… %2%")
                              .arg(AppVoicePacks.installing)
                              .arg(Math.round(Math.min(1, AppVoicePacks.progress) * 100).toLocaleString(Qt.locale(), 'f', 0))
                        : qsTr("Downloading %1…").arg(AppVoicePacks.installing)
                    color: AppTheme.ink1; font.pixelSize: 12; font.weight: Font.Medium
                    font.features: ({ "tnum": 1 }); elide: Text.ElideRight
                }
                TextButton {
                    size: "compact"; text: qsTr("Cancel")
                    Accessible.role: Accessible.Button; Accessible.name: qsTr("Cancel voice pack download")
                    onClicked: packCard.cancelRequested()
                }
            }
            ProgressBar {
                Layout.fillWidth: true
                value: Math.max(0, Math.min(1, AppVoicePacks.progress))
                indeterminate: AppVoicePacks.progress <= 0 || AppVoicePacks.progress >= 1.0
                Accessible.role: Accessible.ProgressBar; Accessible.name: qsTr("Voice pack download progress")
            }
        }
    }

    component ProblemBanner: Rectangle {
        id: errBanner
        property string message: ""
        property bool showRetry: false
        signal retryRequested()
        radius: Ui.radius(10, AppTheme.radius)
        color: AppTheme.cloudSoft
        border.width: 1
        border.color: Ui.tint(AppTheme.cloud, 0.30)
        implicitHeight: errRow.implicitHeight + 16
        RowLayout {
            id: errRow
            x: 12; y: 8; width: errBanner.width - 24; spacing: 8
            Glyph {
                Layout.alignment: Qt.AlignTop; Layout.topMargin: 2
                Layout.preferredWidth: 14; Layout.preferredHeight: 14
                stroke: 2.0; path: Icons.infoCircle; color: AppTheme.cloudInk
            }
            Label {
                Layout.fillWidth: true; text: errBanner.message
                color: AppTheme.cloudInk; font.pixelSize: 12; wrapMode: Text.Wrap
            }
            TextButton {
                visible: errBanner.showRetry; size: "compact"; text: qsTr("Retry")
                Accessible.role: Accessible.Button; Accessible.name: qsTr("Retry loading voices")
                onClicked: errBanner.retryRequested()
            }
        }
    }

    component GeminiKeyCard: Rectangle {
        id: keyCard
        signal addKeyRequested()
        signal useOfflineRequested()
        radius: Ui.radius(10, AppTheme.radius)
        color: AppTheme.fill
        border.width: 1
        border.color: AppTheme.hairline
        implicitHeight: keyCardCol.implicitHeight + 22
        ColumnLayout {
            id: keyCardCol
            x: 14; y: 11; width: keyCard.width - 28; spacing: 8
            Label {
                Layout.fillWidth: true
                text: qsTr("Gemini's voices need your own API key. It's free to get, and you set the monthly limit.")
                color: AppTheme.ink1; font.pixelSize: 13; wrapMode: Text.Wrap
            }
            RowLayout {
                spacing: 8
                TextButton {
                    primary: true; text: qsTr("Add your key")
                    Accessible.role: Accessible.Button; Accessible.name: qsTr("Add your API key")
                    onClicked: keyCard.addKeyRequested()
                }
                TextButton {
                    visible: AppVoicePacks.supported; text: qsTr("Use offline voices")
                    Accessible.role: Accessible.Button; Accessible.name: qsTr("Use offline voices")
                    onClicked: keyCard.useOfflineRequested()
                }
            }
        }
    }

    component FlashLiteCard: Rectangle {
        id: flCard
        radius: Ui.radius(10, AppTheme.radius)
        color: Ui.tint(AppTheme.ink1, 0.04)
        border.width: 1
        border.color: AppTheme.hairline
        implicitHeight: flRow.implicitHeight + 16
        RowLayout {
            id: flRow
            x: 12; y: 8; width: flCard.width - 24; spacing: 12
            ColumnLayout {
                Layout.fillWidth: true; spacing: 1
                Label { text: qsTr("Flash Lite voice"); color: AppTheme.ink1; font.pixelSize: 13; font.weight: Font.Medium }
                Label {
                    Layout.fillWidth: true
                    text: qsTr("Faster and about a third cheaper, with slightly simpler delivery.")
                    color: AppTheme.ink4; font.pixelSize: 12; wrapMode: Text.Wrap
                }
            }
            Switch {
                id: flSwitch
                checked: AppNarration.economy
                Accessible.role: Accessible.CheckBox; Accessible.name: qsTr("Flash Lite voice")
                onToggled: AppNarration.economy = flSwitch.checked
            }
        }
    }

    component VoiceHelpers: QtObject {
        id: helper
        readonly property var avatarPalette: ["#3E5F99", "#7A4E2D", "#2F6B57", "#6B4A82", "#8A3F4A", "#4A5A6B"]

        function avatarColor(name: string): string {
            return helper.avatarPalette[Ui.hash(String(name || "")) % helper.avatarPalette.length]
        }

        function makeVoiceRow(v: var, section: string, badgeSuggested: bool): var {
            let expMs = 0
            if (v && v.expires) {
                const t = new Date(v.expires).getTime()
                if (!isNaN(t)) expMs = t
            }
            return {
                isDesign: false, section: section, voiceId: String((v && v.id) || ""),
                name: String((v && v.name) || ""), title: String((v && (v.title || v.name)) || ""),
                kind: String((v && v.kind) || ""), accent: String((v && v.accent) || ""),
                language: String((v && v.language) || ""), gender: String((v && v.gender) || ""),
                note: String((v && v.note) || ""), summary: String((v && v.summary) || ""),
                engine: String((v && v.engine) || ""), packId: String((v && v.pack) || ""),
                packBytes: Number((v && v.bytes) || 0), installed: !!(v && v.installed),
                recommended: !!(v && v.recommended), badgeSuggested: !!badgeSuggested,
                grade: String((v && v.grade) || ""), quality: String((v && v.quality) || ""), expiresMs: expMs
            }
        }

        function voiceAccentTag(title: string, accent: string, gender: string): string {
            if (accent !== "" && accent.toLowerCase() !== title.toLowerCase()) return accent
            if (gender !== "") return gender === "female" ? qsTr("Female") : gender === "male" ? qsTr("Male") : gender
            return ""
        }

        function voiceSubtitle(kind: string, voiceId: string, engine: string, note: string, summary: string,
                               installed: bool, packBytes: real, expiresMs: real): string {
            const parts = []
            if (kind === "builtin") {
                parts.push(engine !== "" ? engine : qsTr("Built-in"))
                if (note !== "") parts.push(note)
                if (!installed) {
                    const mb = Math.max(1, Math.round(packBytes / 1e6))
                    parts.push(qsTr("%1 MB download").arg(mb.toLocaleString(Qt.locale(), 'f', 0)))
                } else {
                    const speed = AppLocalSpeech.speedOf(voiceId)
                    parts.push(speed > 0 && AppTranslator.language !== ""
                               ? qsTr("%1× real time").arg(speed.toLocaleString(Qt.locale(), 'f', 1)) : qsTr("Ready offline"))
                }
                return parts.join(" · ")
            }
            if (kind === "designed") {
                parts.push(qsTr("Designed"))
                if (expiresMs > 0 && AppTranslator.language !== "")
                    parts.push(qsTr("kept until %1").arg(new Date(expiresMs).toLocaleDateString(Qt.locale(), "MMM yyyy")))
                if (summary !== "") parts.push(summary)
                return parts.join(" · ")
            }
            parts.push("Gemini")
            if (note !== "") parts.push(note)
            else if (summary !== "") parts.push(summary)
            return parts.join(" · ")
        }

        function buildLanguageOptions(open: bool): var {
            const opts = []
            if (AppReader.language !== "") {
                const base = AppReader.language.split(/[-_]/)[0]
                const name = Qt.locale(base).nativeLanguageName || Qt.locale(AppReader.language).nativeLanguageName || AppReader.language
                opts.push({ code: "__book__", label: qsTr("Book (%1)").arg(name) })
            }
            opts.push({ code: "", label: qsTr("All languages") })
            opts.push({ code: "__installed__", label: qsTr("Installed only") })
            if (open) {
                const langs = AppVoicePacks.languages()
                for (let i = 0; i < langs.length; ++i) {
                    const l = langs[i]
                    const suffix = Number(l.installed || 0) > 0 ? qsTr(" (%1 installed)").arg(l.installed) : qsTr(" (%1)").arg(l.count)
                    opts.push({ code: String(l.code || ""), label: String(l.name || "") + suffix })
                }
            }
            return opts
        }
    }

    component PanelHeader: Item {
        id: hdr
        property string source: "builtin"
        property bool offlineDrawerOpen: false
        signal toggleOfflineDrawer()
        signal closeRequested()
        signal sourceSelected(string nextSource)

        implicitHeight: hdrCol.implicitHeight + 34
        ColumnLayout {
            id: hdrCol
            anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top
            anchors.topMargin: 18; anchors.leftMargin: 22; anchors.rightMargin: 22; spacing: 14

            RowLayout {
                Layout.fillWidth: true; spacing: 10
                ColumnLayout {
                    Layout.fillWidth: true; spacing: 3
                    Label { text: qsTr("Narrator"); color: AppTheme.ink1; font.pixelSize: 17; font.weight: Font.DemiBold; font.letterSpacing: -0.17 }
                    Label {
                        Layout.fillWidth: true
                        text: AppReader.title !== "" ? qsTr("For %1. Previews read the page you're on.").arg(AppReader.title) : qsTr("Previews read the page you're on.")
                        color: AppTheme.ink3; font.pixelSize: 13; elide: Text.ElideRight
                    }
                }
                AbstractButton {
                    id: offlineToggleBtn
                    Layout.alignment: Qt.AlignTop; implicitHeight: 28; implicitWidth: offlinePillRow.implicitWidth + 18
                    hoverEnabled: true; focusPolicy: Qt.TabFocus
                    Accessible.role: Accessible.Button; Accessible.name: qsTr("Offline & M4B"); Accessible.checked: hdr.offlineDrawerOpen
                    onClicked: hdr.toggleOfflineDrawer()
                    background: Rectangle {
                        radius: Ui.radius(14, AppTheme.radius)
                        color: hdr.offlineDrawerOpen ? AppTheme.accentSoft : offlineToggleBtn.pressed ? AppTheme.fillPressed : offlineToggleBtn.hovered ? AppTheme.fillHover : AppTheme.fill
                        border.width: hdr.offlineDrawerOpen ? 1 : 0; border.color: Ui.tint(AppTheme.accent, 0.42)
                        Rectangle { anchors.fill: parent; anchors.margins: -2; visible: offlineToggleBtn.visualFocus; radius: Ui.radius(16, AppTheme.radius); color: "transparent"; border.width: 2; border.color: AppTheme.accent }
                    }
                    contentItem: Item {
                        Row {
                            id: offlinePillRow; anchors.centerIn: parent; spacing: 5
                            Glyph { anchors.verticalCenter: parent.verticalCenter; width: 13; height: 13; path: Icons.download; color: hdr.offlineDrawerOpen ? AppTheme.accentInk : AppTheme.ink2 }
                            Label { anchors.verticalCenter: parent.verticalCenter; text: qsTr("Offline & M4B"); color: hdr.offlineDrawerOpen ? AppTheme.accentInk : AppTheme.ink2; font.pixelSize: 12; font.weight: Font.Medium }
                            Rectangle { visible: (AppDownload.active && !AppDownload.finished) || AppAudiobook.busy; anchors.verticalCenter: parent.verticalCenter; width: 6; height: 6; radius: 3; color: AppTheme.accent }
                        }
                    }
                    HoverHandler { cursorShape: Qt.PointingHandCursor }
                    ToolTip.visible: offlineToggleBtn.hovered; ToolTip.text: qsTr("Download chapters offline or export M4B"); ToolTip.delay: 500
                }
                AbstractButton {
                    id: closeBtn
                    Layout.alignment: Qt.AlignTop; implicitWidth: 28; implicitHeight: 28; hoverEnabled: true; focusPolicy: Qt.TabFocus
                    Accessible.role: Accessible.Button; Accessible.name: qsTr("Close")
                    onClicked: hdr.closeRequested()
                    background: Rectangle {
                        radius: Ui.radius(7, AppTheme.radius); color: closeBtn.pressed ? AppTheme.fillPressed : closeBtn.hovered ? AppTheme.fillHover : AppTheme.fill
                        Rectangle { anchors.fill: parent; anchors.margins: -2; visible: closeBtn.visualFocus; radius: Ui.radius(9, AppTheme.radius); color: "transparent"; border.width: 2; border.color: AppTheme.accent }
                    }
                    contentItem: Item { Glyph { anchors.centerIn: parent; width: 13; height: 13; stroke: 2.2; path: Icons.close; color: AppTheme.ink2 } }
                    HoverHandler { cursorShape: Qt.PointingHandCursor }
                    ToolTip.visible: closeBtn.hovered; ToolTip.text: qsTr("Close (Esc)"); ToolTip.delay: 600
                }
            }

            Segmented {
                Layout.fillWidth: true
                model: [
                    { value: "builtin", label: qsTr("On this computer"), subtitle: AppVoicePacks.supported ? qsTr("Free · offline") : qsTr("Unavailable here"), enabled: AppVoicePacks.supported },
                    { value: "gemini", label: qsTr("Gemini"), subtitle: AppAi.hasKey ? qsTr("Most natural") : qsTr("Needs your key") }
                ]
                current: hdr.source
                onActivated: (value) => hdr.sourceSelected(String(value))
            }
        }
        Rectangle { anchors.left: parent.left; anchors.right: parent.right; anchors.bottom: parent.bottom; height: 1; color: Ui.tint(AppTheme.ink1, 0.06) }
    }

    component FilterBar: RowLayout {
        id: fbar
        property string source: "builtin"
        property string query: ""
        property string builtinFilter: "__book__"
        property var languageOptions: []
        readonly property alias searchField: filterInput
        signal filterSelected(string code)
        signal queryChangedByUser(string text)
        signal moveHighlight(int delta)
        signal activateHighlighted()
        signal escapeSearch()

        spacing: 8
        Label {
            Layout.fillWidth: true
            text: fbar.source === "builtin" ? qsTr("Made on this computer: instant, free, private") : qsTr("Gemini voices, with your key")
            color: AppTheme.ink4; font.pixelSize: 11; font.weight: Font.DemiBold; font.letterSpacing: 0.2; elide: Text.ElideRight
        }
        ComboBox {
            visible: AppVoicePacks.supported && fbar.source === "builtin"
            Layout.preferredWidth: 192; implicitHeight: 28; font.pixelSize: 12
            Accessible.role: Accessible.ComboBox; Accessible.name: qsTr("Language filter")
            model: fbar.languageOptions.map(o => o.label)
            currentIndex: { const idx = fbar.languageOptions.findIndex(o => o.code === fbar.builtinFilter); return idx >= 0 ? idx : 0 }
            onActivated: (index) => {
                if (index >= 0 && index < fbar.languageOptions.length)
                    fbar.filterSelected(String(fbar.languageOptions[index].code))
            }
        }
        Rectangle {
            visible: fbar.source === "builtin" || AppAi.hasKey
            Layout.preferredWidth: 164; implicitHeight: 28; radius: Ui.radius(7, AppTheme.radius)
            color: filterInput.activeFocus ? AppTheme.fillHover : AppTheme.fill
            border.width: filterInput.activeFocus ? 1.5 : 0; border.color: AppTheme.accent
            Glyph { id: fSearchIcon; anchors.left: parent.left; anchors.leftMargin: 8; anchors.verticalCenter: parent.verticalCenter; width: 13; height: 13; path: Icons.search; color: AppTheme.ink4 }
            TextInput {
                id: filterInput
                anchors.left: fSearchIcon.right; anchors.right: fClearBtn.visible ? fClearBtn.left : parent.right
                anchors.leftMargin: 6; anchors.rightMargin: 6; anchors.verticalCenter: parent.verticalCenter
                color: AppTheme.ink1; selectionColor: AppTheme.accentSoft; font.pixelSize: 12; clip: true; text: fbar.query
                Accessible.role: Accessible.EditableText; Accessible.name: qsTr("Filter voices")
                onTextEdited: fbar.queryChangedByUser(filterInput.text)
                Keys.onDownPressed: (event) => { fbar.moveHighlight(1); event.accepted = true }
                Keys.onUpPressed: (event) => { fbar.moveHighlight(-1); event.accepted = true }
                Keys.onReturnPressed: (event) => { fbar.activateHighlighted(); event.accepted = true }
                Keys.onEnterPressed: (event) => { fbar.activateHighlighted(); event.accepted = true }
                Keys.onEscapePressed: (event) => {
                    if (filterInput.text !== "") { fbar.queryChangedByUser(""); event.accepted = true }
                    else { fbar.escapeSearch(); event.accepted = false }
                }
                Label { anchors.verticalCenter: parent.verticalCenter; visible: filterInput.text === "" && !filterInput.activeFocus; text: qsTr("Filter voices…"); color: AppTheme.ink4; font.pixelSize: 12 }
            }
            AbstractButton {
                id: fClearBtn
                anchors.right: parent.right; anchors.rightMargin: 4; anchors.verticalCenter: parent.verticalCenter
                visible: fbar.query !== ""; implicitWidth: 20; implicitHeight: 20; hoverEnabled: true; focusPolicy: Qt.NoFocus
                Accessible.role: Accessible.Button; Accessible.name: qsTr("Clear filter")
                contentItem: Glyph { anchors.centerIn: parent; width: 10; height: 10; path: Icons.close; color: AppTheme.ink3 }
                background: Rectangle { radius: 10; color: fClearBtn.hovered ? AppTheme.fillHover : "transparent" }
                onClicked: fbar.queryChangedByUser("")
            }
        }
    }

    component StyleRow: RowLayout {
        id: srow
        property bool styleDisabled: false
        property real sheetWidth: 680
        spacing: 14
        Label { text: qsTr("Style"); color: AppTheme.ink1; font.pixelSize: 13; font.weight: Font.Medium }
        Segmented {
            Layout.preferredWidth: Math.min(280, Math.max(200, srow.sheetWidth * 0.42)); compact: true
            model: [
                { value: "plain", label: qsTr("Plain"), enabled: true },
                { value: "natural", label: qsTr("Natural"), enabled: !srow.styleDisabled },
                { value: "dramatic", label: qsTr("Dramatic"), enabled: !srow.styleDisabled }
            ]
            current: srow.styleDisabled ? "plain" : AppNarration.performance
            onActivated: (value) => AppNarration.performance = String(value)
        }
        Label {
            Layout.fillWidth: true; color: AppTheme.ink4; font.pixelSize: 12; elide: Text.ElideRight
            text: srow.styleDisabled ? qsTr("Voices on this computer read plainly.")
                : AppNarration.performance === "plain" ? qsTr("Even, clear, no direction.")
                : AppNarration.performance === "dramatic" ? qsTr("Fuller performance.") : qsTr("Mood follows each scene.")
        }
    }

    radius: Ui.radius(10, AppTheme.radius)
    color: AppTheme.fill
    border.width: 1
    border.color: AppTheme.hairline
    implicitHeight: drawerCol.implicitHeight + 22
    Accessible.role: Accessible.Pane
    Accessible.name: qsTr("Offline download and M4B export")

    ColumnLayout {
        id: drawerCol
        x: 14
        y: 11
        width: drawer.width - 28
        spacing: 8

        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            Glyph {
                Layout.preferredWidth: 14
                Layout.preferredHeight: 14
                path: Icons.download
                color: AppTheme.accentInk
            }
            Label {
                Layout.fillWidth: true
                text: qsTr("Offline narration & M4B export")
                color: AppTheme.ink1
                font.pixelSize: 13
                font.weight: Font.DemiBold
                elide: Text.ElideRight
            }
            Label {
                visible: drawer.hasBook && Number(drawer.estimate.chapters || 0) > 0
                text: {
                    const chCount = Number(drawer.estimate.chapters || 0)
                    const mins = Format.duration(Math.max(1, Number(drawer.estimate.minutes || 0)))
                    const cost = drawer.formatCost(drawer.estimate)
                    return chCount > 1
                        ? qsTr("%n chapters", "", chCount) + " · " + mins + " · " + cost
                        : mins + " · " + cost
                }
                color: AppTheme.ink3
                font.pixelSize: 12
                font.features: ({ "tnum": 1 })
                elide: Text.ElideRight
            }
        }

        Label {
            visible: !drawer.hasBook
            Layout.fillWidth: true
            text: qsTr("Open a book to pre-download narration for offline listening or export an M4B audiobook.")
            color: AppTheme.ink3
            font.pixelSize: 12
            wrapMode: Text.Wrap
        }

        RowLayout {
            visible: drawer.hasBook
            Layout.fillWidth: true
            spacing: 8

            Segmented {
                id: scopeSelector
                compact: true
                Layout.fillWidth: true
                Accessible.name: qsTr("Download scope")
                model: [
                    { value: "chapter", label: qsTr("This chapter") },
                    { value: "next5", label: qsTr("Next 5") },
                    { value: "book", label: qsTr("Whole book") }
                ]
                current: drawer.scope
                onActivated: (value) => drawer.scope = String(value)
            }

            TextButton {
                id: downloadBtn
                size: "compact"
                primary: true
                enabled: drawer.hasBook && !drawer.downloadInProgress
                         && Number(drawer.estimate.chapters || 0) > 0
                         && drawer.canDownloadVoice
                text: qsTr("Download for offline")
                Accessible.role: Accessible.Button
                Accessible.name: qsTr("Download for offline")
                ToolTip.visible: downloadBtn.hovered && !downloadBtn.enabled
                ToolTip.text: drawer.downloadInProgress
                              ? qsTr("A download is already in progress")
                              : !drawer.canDownloadVoice
                                ? qsTr("Choose an installed or available voice first")
                                : qsTr("No speakable text in this range")
                ToolTip.delay: 400
                onClicked: AppDownload.start(drawer.firstChapter, drawer.lastChapter)
            }

            TextButton {
                id: exportM4bBtn
                size: "compact"
                glyph: Icons.disc
                enabled: drawer.downloadReadyForBook && !AppAudiobook.busy
                text: qsTr("Export M4B…")
                Accessible.role: Accessible.Button
                Accessible.name: qsTr("Export M4B audiobook")
                ToolTip.visible: exportM4bBtn.hovered && !exportM4bBtn.enabled
                ToolTip.text: AppAudiobook.busy
                              ? qsTr("Export already in progress")
                              : qsTr("Download narration for this book first")
                ToolTip.delay: 400
                onClicked: AppPicker.chooseSaveFile(
                    qsTr("Export M4B audiobook"),
                    drawer.suggestedM4bName(),
                    qsTr("Audiobooks"),
                    ["*.m4b"],
                    "export-m4b"
                )
            }
        }

        // Live download progress & Pause / Resume / Cancel controls.
        ColumnLayout {
            visible: drawer.downloadInProgress
            Layout.fillWidth: true
            spacing: 6

            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                Label {
                    Layout.fillWidth: true
                    text: {
                        const ready = drawer.formatMinutes(AppDownload.minutesReady)
                        const total = drawer.formatMinutes(Math.max(1, AppDownload.minutesTotal))
                        const eta = AppDownload.running ? drawer.formatEta(AppDownload.secondsLeft) : ""
                        const prefix = AppDownload.running ? qsTr("Downloading") : qsTr("Paused")
                        return eta !== ""
                            ? qsTr("%1 · %2 / %3 · %4").arg(prefix).arg(ready).arg(total).arg(eta)
                            : qsTr("%1 · %2 / %3").arg(prefix).arg(ready).arg(total)
                    }
                    color: AppTheme.ink2
                    font.pixelSize: 12
                    font.features: ({ "tnum": 1 })
                    elide: Text.ElideRight
                }
                TextButton {
                    visible: AppDownload.running
                    size: "compact"
                    text: qsTr("Pause")
                    Accessible.role: Accessible.Button
                    Accessible.name: qsTr("Pause offline download")
                    onClicked: AppDownload.pause()
                }
                TextButton {
                    visible: !AppDownload.running
                    size: "compact"
                    text: qsTr("Resume")
                    Accessible.role: Accessible.Button
                    Accessible.name: qsTr("Resume offline download")
                    onClicked: AppDownload.resume()
                }
                TextButton {
                    size: "compact"
                    ghost: true
                    text: qsTr("Cancel")
                    Accessible.role: Accessible.Button
                    Accessible.name: qsTr("Cancel offline download")
                    onClicked: AppDownload.cancel()
                }
            }

            ProgressBar {
                Layout.fillWidth: true
                value: Math.max(0, Math.min(1, AppDownload.fraction))
                indeterminate: AppDownload.running && AppDownload.fraction <= 0
                Accessible.role: Accessible.ProgressBar
                Accessible.name: qsTr("Offline narration download progress")
            }
        }

        // Completed download confirmation.
        RowLayout {
            visible: drawer.downloadReadyForBook
            Layout.fillWidth: true
            spacing: 6

            Glyph {
                Layout.preferredWidth: 14
                Layout.preferredHeight: 14
                stroke: 2.3
                path: Icons.check
                color: AppTheme.positive
            }
            Label {
                Layout.fillWidth: true
                text: qsTr("Ready offline (%1). You can export an M4B audiobook now.")
                      .arg(Format.duration(Math.max(1, AppDownload.minutesTotal)))
                color: AppTheme.positiveInk
                font.pixelSize: 12
                elide: Text.ElideRight
            }
        }

        // Download error notice.
        Label {
            visible: AppDownload.problem !== ""
            Layout.fillWidth: true
            text: AppDownload.problem
            color: AppTheme.cloudInk
            font.pixelSize: 12
            wrapMode: Text.Wrap
        }

        // Active M4B export progress.
        ColumnLayout {
            visible: AppAudiobook.busy
            Layout.fillWidth: true
            spacing: 6

            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                Label {
                    Layout.fillWidth: true
                    text: AppAudiobook.progress > 0
                          ? qsTr("Exporting M4B audiobook… %1%")
                                .arg(Math.round(Math.max(0, Math.min(1, AppAudiobook.progress)) * 100)
                                     .toLocaleString(Qt.locale(), 'f', 0))
                          : qsTr("Exporting M4B audiobook…")
                    color: AppTheme.ink2
                    font.pixelSize: 12
                    font.features: ({ "tnum": 1 })
                    elide: Text.ElideRight
                }
                TextButton {
                    size: "compact"
                    ghost: true
                    text: qsTr("Cancel")
                    Accessible.role: Accessible.Button
                    Accessible.name: qsTr("Cancel M4B export")
                    onClicked: AppAudiobook.cancel()
                }
            }
            ProgressBar {
                Layout.fillWidth: true
                value: Math.max(0, Math.min(1, AppAudiobook.progress))
                indeterminate: AppAudiobook.progress <= 0
                Accessible.role: Accessible.ProgressBar
                Accessible.name: qsTr("M4B audiobook export progress")
            }
        }

        // M4B export error notice.
        Label {
            visible: AppAudiobook.problem !== ""
            Layout.fillWidth: true
            text: AppAudiobook.problem
            color: AppTheme.cloudInk
            font.pixelSize: 12
            wrapMode: Text.Wrap
        }

        // Saved M4B status + Reveal action.
        RowLayout {
            visible: !AppAudiobook.busy && AppAudiobook.saved !== ""
            Layout.fillWidth: true
            spacing: 8

            Glyph {
                Layout.preferredWidth: 14
                Layout.preferredHeight: 14
                stroke: 2.3
                path: Icons.check
                color: AppTheme.positive
            }
            Label {
                Layout.fillWidth: true
                text: qsTr("Saved %1").arg(drawer.savedBasename(AppAudiobook.saved))
                color: AppTheme.positiveInk
                font.pixelSize: 12
                elide: Text.ElideMiddle
            }
            TextButton {
                size: "compact"
                text: qsTr("Reveal")
                Accessible.role: Accessible.Button
                Accessible.name: qsTr("Reveal saved M4B file")
                onClicked: AppAudiobook.revealSaved()
            }
        }
    }
}
