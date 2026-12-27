pragma ComponentBehavior: Bound
import QtCore
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ClothboundCore
import "../components"

import "../components/Icons.js" as Icons
import "../components/Ui.js" as Ui

// The reading companion, beside the page: Ask about the book, Previously…,
// Who's who, Pictures (opt-in Labs), and selection actions (Define, Explain,
// Translate). Inactive tabs and first-run chooser unload lazily via Loaders.
FocusScope {
    id: panel

    property bool open: false
    // Kept for EpubReader binding; Companion wears app chrome (AppTheme.drawer + AppTheme.accent).
    property var look
    // "ask", "recap", "whoswho", "pictures", or "selection" (define, explain, translate).
    property string tab: "ask"
    property bool clearConfirmOpen: false
    property string pendingDraft: ""
    property bool pendingFocusComposer: false
    property string throttledAnswer: ""
    property string throttledRendered: ""
    property int throttledFormat: TextEdit.MarkdownText

    readonly property int defaultWidth: 384
    readonly property int minWidth: 320
    readonly property int maxWidth: Math.max(panel.minWidth, Math.min(760, Math.floor((panel.parent && panel.parent.width > 0 ? panel.parent.width : 1280) * 0.56)))
    property real preferredWidth: uiSettings.companionWidth
    readonly property bool resizing: resizeDrag.active
    readonly property bool mirrored: LayoutMirroring.enabled
    readonly property string speakerIcon: "M4.5 9.5 H8.5 L13.5 5.5 V18.5 L8.5 14.5 H4.5 Z M16.5 9 A4.2 4.2 0 0 1 16.5 15 M19 6.5 A7.5 7.5 0 0 1 19 17.5"

    // Updated only after the drawer finishes sliding so readingStage / WebEngine
    // never resize or reflow mid-animation.
    property bool settledOpen: false
    readonly property bool sliding: slideAnim.running
    property real slideProgress: panel.open ? 1 : 0

    signal closed()
    signal jumpRequested(int chapter, int offset)
    signal saveAsNote(string quote, string note)
    signal showAiSettingsRequested()
    signal toastMessage(string message)

    // App-chrome palette independent of Paper/Sepia reading themes.
    palette.window: AppTheme.drawer; palette.windowText: AppTheme.ink1
    palette.base: AppTheme.fill; palette.alternateBase: AppTheme.fillHover
    palette.text: AppTheme.ink1; palette.placeholderText: AppTheme.ink4
    palette.button: AppTheme.fill; palette.buttonText: AppTheme.ink1
    palette.mid: AppTheme.ink3; palette.midlight: AppTheme.hairline
    palette.dark: AppTheme.separator; palette.light: AppTheme.raised; palette.shadow: AppTheme.shadow
    palette.highlight: AppTheme.accent; palette.highlightedText: AppTheme.accentOn
    palette.link: AppTheme.accentInk; palette.linkVisited: AppTheme.accentSoft
    palette.toolTipBase: AppTheme.overlay; palette.toolTipText: AppTheme.ink1

    Settings { id: companionChoice; location: AppRuntime.settingsUrl; category: "companion"; property bool notNow: false }
    Settings {
        id: uiSettings
        location: AppRuntime.settingsUrl
        category: "ui"
        property int companionWidth: 384
    }
    Settings {
        id: labsSettings
        location: AppRuntime.settingsUrl
        category: "labs"
        property bool pictures: false
    }

    Connections {
        target: uiSettings
        function onCompanionWidthChanged() {
            if (!panel.resizing && !snapWidthAnim.running)
                panel.preferredWidth = uiSettings.companionWidth
        }
    }
    NumberAnimation {
        id: snapWidthAnim
        target: panel; property: "preferredWidth"
        duration: AppTheme.reducedMotion ? 0 : 180
        easing.type: Easing.OutCubic
        onFinished: uiSettings.companionWidth = Math.round(panel.width)
    }

    function focusComposer() {
        panel.pendingFocusComposer = true
        Qt.callLater(() => {
            if (!panel || !panel.open || panel.choosing || panel.tab !== "ask")
                return
            const askTab = askLoader.item as CompanionAskTab
            if (askTab) {
                panel.pendingFocusComposer = false
                askTab.focusComposer()
            }
        })
    }
    function show(which, focusInput) {
        if (which)
            tab = (which === "pictures" && !showPicturesTab) ? "ask" : which
        clearConfirmOpen = false
        open = true
        if (focusInput && !choosing && tab === "ask") {
            forceActiveFocus()
            focusComposer()
        }
    }
    function close() {
        if (!open)
            return
        resizeDrag.active = false
        clearConfirmOpen = false
        pendingFocusComposer = false
        const picTab = picturesLoader.item as CompanionPicturesTab
        if (picTab)
            picTab.closePreview()
        open = false
        closed()
    }
    function showTab(which) {
        const nextTab = (which === "pictures" && !panel.showPicturesTab) ? "ask" : String(which || "ask")
        panel.tab = nextTab
        panel.clearConfirmOpen = false
        if (nextTab === "recap") {
            if (!AppAi.hasKey && !AppAi.hasLocal && !AppCompanion.recapLoaded)
                return
            const stale = (AppCompanion.studyMode && AppCompanion.scope !== "upto")
                ? (AppCompanion.recapChapter !== -1) : (AppCompanion.recapChapter !== AppReader.chapter)
            if (!AppCompanion.recapLoaded || stale || AppCompanion.problem !== "")
                AppCompanion.recap()
        } else if (nextTab === "whoswho" && (AppAi.hasKey || AppAi.hasLocal || AppCompanion.peopleLoaded)) {
            AppCompanion.whosWho()
        }
    }
    function flushStreamRender(force) {
        streamThrottle.stop()
        const raw = AppCompanion.answer || ""
        if (!force && raw === panel.throttledAnswer)
            return
        panel.throttledAnswer = raw
        if (raw === "") {
            panel.throttledFormat = TextEdit.MarkdownText
            panel.throttledRendered = ""
        } else {
            const hasM = AppCompanion.hasMath(raw)
            panel.throttledFormat = hasM ? TextEdit.RichText : TextEdit.MarkdownText
            panel.throttledRendered = hasM ? AppCompanion.formatDisplayHtml(raw, AppTheme.fill) : AppCompanion.sanitizeMarkdown(raw)
        }
    }
    function askAboutSelection(subjectText) {
        const subj = String(subjectText || "").trim()
        const draft = subj !== "" ? qsTr("Tell me more about “%1”").arg(subj.length > 100 ? subj.slice(0, 100).trim() + "…" : subj) : ""
        panel.clearConfirmOpen = false
        panel.pendingDraft = draft
        panel.pendingFocusComposer = true
        panel.tab = "ask"
        const askTab = askLoader.item as CompanionAskTab
        if (askTab) {
            if (draft !== "") {
                panel.pendingDraft = ""
                askTab.setDraft(draft)
            }
            panel.pendingFocusComposer = false
            askTab.focusComposer()
        }
    }

    readonly property bool isSelectionFeature: AppCompanion.feature === "define" || AppCompanion.feature === "explain" || AppCompanion.feature === "translate"
    readonly property bool activeSelectionBusy: AppCompanion.busy && panel.isSelectionFeature
    readonly property string activeSelectionFeature: panel.activeSelectionBusy ? AppCompanion.feature
        : (AppCompanion.selectionFeature !== "" ? AppCompanion.selectionFeature : (panel.isSelectionFeature ? AppCompanion.feature : ""))
    readonly property string activeSelectionWhere: panel.activeSelectionBusy ? AppCompanion.where
        : (AppCompanion.selectionWhere !== "" ? AppCompanion.selectionWhere : AppCompanion.where)
    readonly property bool activeSelectionWhereLocal: panel.activeSelectionBusy ? AppCompanion.whereLocal
        : (AppCompanion.selectionFeature !== "" ? AppCompanion.selectionWhereLocal : AppCompanion.whereLocal)
    readonly property bool selectionFeature: panel.activeSelectionFeature !== ""
    readonly property bool showPicturesTab: !AppCompanion.studyMode && (labsSettings.pictures || AppIllustrator.pictures.length > 0)
    readonly property string routeFeature: panel.tab === "selection" ? (panel.activeSelectionFeature || "explain")
                                         : panel.tab === "pictures" ? "illustrate" : panel.tab
    readonly property bool choosing: !AppAi.hasKey && !AppAi.hasLocal && !companionChoice.notNow
    readonly property string featureName: panel.activeSelectionFeature === "define" ? qsTr("Define")
                                        : panel.activeSelectionFeature === "explain" ? qsTr("Explain")
                                        : panel.activeSelectionFeature === "translate" ? qsTr("Translate") : ""
    readonly property string headerWhere: {
        void(AppAi.preset); void(AppAi.hasKey); void(AppAi.hasLocal); void(AppAi.localIsLoopback); void(AppAi.overrideCount)
        void(AppIllustrator.available); void(AppIllustrator.budgetOk)
        if (panel.tab === "pictures")
            return (AppIllustrator.available && AppIllustrator.budgetOk) ? "cloud" : "none"
        if (panel.tab === "selection" && panel.activeSelectionFeature === "define" && panel.activeSelectionWhereLocal)
            return "local"
        const route = AppAi.routeFor(panel.routeFeature)
        return route === "local" ? (AppAi.localIsLoopback ? "local" : "cloud") : (route === "cloud" ? "cloud" : "none")
    }
    readonly property string headerWhereLabel: {
        void(AppAi.preset); void(AppAi.hasKey); void(AppAi.hasLocal); void(AppAi.localIsLoopback)
        void(AppAi.localName); void(AppAi.overrideCount); void(AppAi.providerName); void(AppAi.cloudProvider)
        void(AppAi.cloudImageProvider); void(AppAi.activeImageProviderName)
        void(AppIllustrator.available); void(AppIllustrator.budgetOk); void(AppIllustrator.providerName)
        if (panel.tab === "pictures")
            return !AppIllustrator.available ? qsTr("Unavailable") : (AppIllustrator.budgetOk ? (AppIllustrator.providerName || qsTr("Cloud")) : qsTr("Budget cap"))
        if (panel.tab === "selection" && panel.activeSelectionFeature === "define" && panel.activeSelectionWhereLocal)
            return panel.activeSelectionWhere === qsTr("Dictionary on this computer") ? qsTr("Dictionary") : qsTr("This computer")
        const route = AppAi.routeFor(panel.routeFeature)
        if (route === "local")
            return AppAi.localIsLoopback ? qsTr("This computer") : (AppAi.localName || qsTr("Remote"))
        return route === "cloud" ? (AppAi.providerName || qsTr("Cloud")) : qsTr("Not set up")
    }
    readonly property string effectiveTrustScope: panel.tab === "ask" ? AppCompanion.scope
                                                : (AppCompanion.studyMode && AppCompanion.scope !== "upto" ? "book" : "upto")
    readonly property string trustScopeText: panel.effectiveTrustScope === "shelf"
        ? (AppCompanion.shelfLabel !== "" ? qsTr("Shelf · %1").arg(AppCompanion.shelfLabel) : qsTr("Across your library"))
        : panel.effectiveTrustScope === "book" ? qsTr("Whole document")
        : qsTr("Up to page (%1%). Never ahead.").arg(Math.round(AppReader.progress * 100))
    readonly property string trustScopeTooltip: panel.effectiveTrustScope === "shelf"
        ? (AppCompanion.shelfLabel !== "" ? qsTr("Searches and cites passages across books in %1.").arg(AppCompanion.shelfLabel)
                                          : qsTr("Searches and cites passages across your library."))
        : panel.effectiveTrustScope === "book" ? qsTr("Reads the whole document, including proofs, results, and appendices.")
        : qsTr("Knows the book up to your page (%1%). Never ahead.").arg(Math.round(AppReader.progress * 100))

    onShowPicturesTabChanged: { if (!panel.showPicturesTab && panel.tab === "pictures") panel.tab = "ask" }
    onChoosingChanged: {
        if (panel.choosing || (!AppAi.hasKey && !AppAi.hasLocal))
            return
        if (AppCompanion.hasPendingSetup) {
            AppCompanion.resumePendingSetup()
            if (panel.tab === "ask")
                panel.focusComposer()
        } else {
            AppCompanion.clearProblem()
            if (panel.tab === "recap" && !AppCompanion.recapLoaded) AppCompanion.recap()
            else if (panel.tab === "whoswho" && !AppCompanion.peopleLoaded) AppCompanion.whosWho()
            else if (panel.tab === "ask") panel.focusComposer()
        }
    }
    onOpenChanged: {
        if (!panel.open) resizeDrag.active = false
        if (AppTheme.reducedMotion) panel.settledOpen = panel.open
    }
    Component.onCompleted: panel.flushStreamRender(true)

    Timer { id: streamThrottle; interval: 60; repeat: false; onTriggered: panel.flushStreamRender(false) }
    Connections {
        target: AppNarration
        function onResponseSpeechProblem(message) { if (message && message !== "") panel.toastMessage(message) }
    }
    Connections {
        target: AppIllustrator
        function onSavedCopy(path) { panel.toastMessage(qsTr("Saved to %1").arg(String(path || "").replace(/^.*\/(Pictures\/)/, "$1"))) }
        function onSaveFailed(message) { panel.toastMessage(message || qsTr("Couldn't save a copy of this picture")) }
    }
    Connections {
        target: AppTheme
        function onChanged() { if (panel.throttledAnswer !== "") panel.flushStreamRender(true) }
    }
    Connections {
        target: AppCompanion
        function onAnswerChanged() {
            if (!AppCompanion.busy || AppCompanion.answer === "" || panel.throttledAnswer === "")
                panel.flushStreamRender(false)
            else if (!streamThrottle.running)
                streamThrottle.start()
        }
        function onBusyChanged() { panel.flushStreamRender(false) }
        function onReadingModeChanged() { if (AppCompanion.studyMode && panel.tab === "pictures") panel.tab = "ask" }
        function onOpenAskRequested() { panel.show("ask", true) }
    }

    Keys.onEscapePressed: (event) => {
        const picTab = picturesLoader.item as CompanionPicturesTab
        if (picTab && picTab.previewOpened) picTab.closePreview()
        else if (panel.clearConfirmOpen) panel.clearConfirmOpen = false
        else panel.close()
    }

    Behavior on slideProgress {
        NumberAnimation {
            id: slideAnim
            duration: AppTheme.reducedMotion ? 110 : (panel.open ? 260 : 210)
            easing.type: panel.open ? Easing.OutQuint : Easing.OutCubic
            onRunningChanged: { if (!slideAnim.running) panel.settledOpen = panel.open }
        }
    }

    width: Math.max(panel.minWidth, Math.min(panel.maxWidth, Math.round(panel.preferredWidth)))
    readonly property real slideTravel: panel.width + 24
    x: AppTheme.reducedMotion
       ? (panel.mirrored ? 0 : (panel.parent ? panel.parent.width - panel.width : 0))
       : (panel.mirrored ? -panel.slideTravel * (1 - panel.slideProgress)
                         : (panel.parent ? panel.parent.width - panel.width + panel.slideTravel * (1 - panel.slideProgress) : 0))
    opacity: AppTheme.reducedMotion ? panel.slideProgress : Math.min(1, panel.slideProgress * 2.5)
    visible: AppTheme.reducedMotion ? panel.opacity > 0.01 : panel.slideProgress > 0.005
    Accessible.role: Accessible.Pane
    Accessible.name: qsTr("Companion")

    // Soft shadow toward the page (RTL-aware).
    Rectangle {
        x: panel.mirrored ? panel.width : -width
        width: 18; height: panel.height
        gradient: Gradient {
            orientation: Gradient.Horizontal
            GradientStop { position: panel.mirrored ? 0 : 1; color: Ui.tint("#000000", AppTheme.light ? 0.08 : 0.30) }
            GradientStop { position: panel.mirrored ? 1 : 0; color: "transparent" }
        }
    }
    Rectangle {
        anchors.fill: parent
        color: AppTheme.drawer
        Rectangle {
            x: panel.mirrored ? panel.width - 1 : 0
            width: 1; height: panel.height
            color: panel.look && !panel.look.dark && !AppTheme.light ? Ui.tint("#000000", 0.20) : AppTheme.hairline
        }
    }
    MouseArea { anchors.fill: parent; acceptedButtons: Qt.AllButtons; onWheel: (wheel) => wheel.accepted = true }

    // Invisible 8px inner-edge resize sash (RTL-aware, double-click resets to defaultWidth).
    MouseArea {
        id: resizeDrag
        property bool active: false
        property bool moved: false
        property real startParentX: 0
        property real startWidth: 384
        function finishDrag() {
            if (!resizeDrag.active) return
            const didMove = resizeDrag.moved
            resizeDrag.active = false; resizeDrag.moved = false
            if (didMove) uiSettings.companionWidth = Math.round(panel.width)
        }
        x: panel.mirrored ? panel.width - 4 : -4
        y: 0; width: 8; height: panel.height; z: 20
        enabled: panel.open; hoverEnabled: true
        acceptedButtons: Qt.LeftButton; cursorShape: Qt.SizeHorCursor
        onPressed: (mouse) => {
            if (!panel.parent) return
            snapWidthAnim.stop()
            const pt = resizeDrag.mapToItem(panel.parent, mouse.x, mouse.y)
            resizeDrag.startParentX = pt.x; resizeDrag.startWidth = panel.width
            resizeDrag.moved = false; resizeDrag.active = true
        }
        onPositionChanged: (mouse) => {
            if (!resizeDrag.active || !resizeDrag.pressed || !panel.parent) return
            const pt = resizeDrag.mapToItem(panel.parent, mouse.x, mouse.y)
            const delta = panel.mirrored ? (pt.x - resizeDrag.startParentX) : (resizeDrag.startParentX - pt.x)
            if (!resizeDrag.moved && Math.abs(delta) < 1) return
            resizeDrag.moved = true
            panel.preferredWidth = Math.max(panel.minWidth, Math.min(panel.maxWidth, Math.round(resizeDrag.startWidth + delta)))
        }
        onReleased: (mouse) => resizeDrag.finishDrag()
        onCanceled: resizeDrag.finishDrag()
        onDoubleClicked: (mouse) => {
            resizeDrag.active = false; resizeDrag.moved = false
            const target = Math.max(panel.minWidth, Math.min(panel.maxWidth, panel.defaultWidth))
            if (AppTheme.reducedMotion) {
                panel.preferredWidth = target; uiSettings.companionWidth = target
            } else {
                snapWidthAnim.stop(); snapWidthAnim.from = panel.width; snapWidthAnim.to = target; snapWidthAnim.start()
            }
        }
        Rectangle {
            x: 3; y: 0; width: 2; height: resizeDrag.height; color: AppTheme.accent
            opacity: resizeDrag.active ? 0.8 : (resizeDrag.containsMouse ? 0.45 : 0)
            Behavior on opacity { enabled: !AppTheme.reducedMotion; NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }
        }
    }

    // Response speech toggle button (kept on CompanionPanel for API & test compatibility).
    component SpeakButton: AbstractButton {
        id: speakBtn
        property string itemId: ""
        property string responseText: ""
        property bool inlineMode: false
        readonly property bool isThisItem: speakBtn.itemId !== "" && AppNarration.speakingResponseId === speakBtn.itemId
        readonly property bool bufferingThis: speakBtn.isThisItem && AppNarration.responseBuffering
        readonly property bool activeThis: speakBtn.isThisItem && AppNarration.speakingResponse
        readonly property bool stopping: speakBtn.activeThis && !speakBtn.bufferingThis

        implicitHeight: speakBtn.inlineMode ? 22 : 28
        implicitWidth: speakRow.implicitWidth + (speakBtn.inlineMode ? 12 : 20)
        hoverEnabled: true; focusPolicy: Qt.TabFocus
        Accessible.role: Accessible.Button
        Accessible.name: speakBtn.activeThis ? qsTr("Stop reading response") : qsTr("Listen to response")
        HoverHandler { cursorShape: Qt.PointingHandCursor }
        ToolTip.visible: speakBtn.hovered; ToolTip.delay: 500
        ToolTip.text: speakBtn.bufferingThis ? qsTr("Preparing voice…")
                    : speakBtn.stopping ? qsTr("Stop reading aloud") : qsTr("Read response aloud")
        onClicked: (speakBtn.activeThis || speakBtn.bufferingThis) ? AppNarration.stopResponse()
                                                                   : AppNarration.speakResponse(speakBtn.responseText, speakBtn.itemId)
        background: Rectangle {
            radius: Ui.radius(speakBtn.inlineMode ? 5 : 7, AppTheme.radius)
            color: speakBtn.activeThis
                 ? (speakBtn.pressed ? Ui.tint(AppTheme.accent, 0.28) : speakBtn.hovered ? Ui.tint(AppTheme.accent, 0.22) : AppTheme.accentSoft)
                 : speakBtn.inlineMode
                 ? (speakBtn.pressed ? AppTheme.fillPressed : speakBtn.hovered ? AppTheme.fillHover : "transparent")
                 : (speakBtn.pressed ? Ui.tint(AppTheme.ink1, 0.16) : speakBtn.hovered ? Ui.tint(AppTheme.ink1, 0.12) : Ui.tint(AppTheme.ink1, 0.08))
            border.width: speakBtn.activeThis ? 1 : 0; border.color: Ui.tint(AppTheme.accent, 0.42)
            Behavior on color { enabled: !AppTheme.reducedMotion; ColorAnimation { duration: 100 } }
            Rectangle {
                anchors.fill: parent; anchors.margins: speakBtn.inlineMode ? -2 : -3
                visible: speakBtn.visualFocus; radius: Ui.radius(speakBtn.inlineMode ? 7 : 10, AppTheme.radius)
                color: "transparent"; border.width: 2; border.color: AppTheme.accent
            }
        }
        contentItem: Item {
            Row {
                id: speakRow; anchors.centerIn: parent; spacing: speakBtn.inlineMode ? 4 : 6
                Glyph {
                    visible: !speakBtn.activeThis && !speakBtn.bufferingThis; anchors.verticalCenter: parent.verticalCenter
                    width: speakBtn.inlineMode ? 12 : 14; height: speakBtn.inlineMode ? 12 : 14; stroke: 1.85; path: panel.speakerIcon
                    color: speakBtn.inlineMode ? (speakBtn.hovered ? AppTheme.ink1 : AppTheme.ink4) : AppTheme.ink1
                }
                BusyIndicator {
                    visible: speakBtn.bufferingThis; running: speakBtn.bufferingThis; anchors.verticalCenter: parent.verticalCenter
                    padding: 0; implicitWidth: speakBtn.inlineMode ? 13 : 15; implicitHeight: speakBtn.inlineMode ? 13 : 15
                    palette.highlight: AppTheme.accentInk
                }
                Rectangle {
                    visible: speakBtn.stopping; anchors.verticalCenter: parent.verticalCenter
                    width: speakBtn.inlineMode ? 8 : 9; height: speakBtn.inlineMode ? 8 : 9; radius: 2; color: AppTheme.accentInk
                }
                Label {
                    anchors.verticalCenter: parent.verticalCenter
                    text: speakBtn.activeThis ? qsTr("Stop") : qsTr("Listen")
                    color: speakBtn.activeThis ? AppTheme.accentInk
                         : speakBtn.inlineMode ? (speakBtn.hovered ? AppTheme.ink1 : AppTheme.ink4) : AppTheme.ink1
                    font.pixelSize: speakBtn.inlineMode ? 11 : 12; font.weight: speakBtn.activeThis ? Font.DemiBold : Font.Medium
                }
            }
        }
    }

    component ModeBtn: AbstractButton {
        id: mBtn
        property bool activeMode: false
        property string tip: ""
        implicitWidth: mLbl.implicitWidth + 14; hoverEnabled: true; focusPolicy: Qt.TabFocus
        Accessible.role: Accessible.RadioButton; Accessible.checked: mBtn.activeMode
        HoverHandler { cursorShape: Qt.PointingHandCursor }
        ToolTip.visible: mBtn.hovered && mBtn.tip !== ""; ToolTip.delay: 500; ToolTip.text: mBtn.tip
        background: null
        contentItem: Label {
            id: mLbl; text: mBtn.text
            color: mBtn.activeMode ? AppTheme.ink1 : (mBtn.hovered ? AppTheme.ink2 : AppTheme.ink3)
            font.pixelSize: 11; font.weight: mBtn.activeMode ? Font.Medium : Font.Normal
            horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // --- Header block (title, Story|Study pill, segmented tabs, scope & provider) ---
        ColumnLayout {
            Layout.fillWidth: true
            Layout.topMargin: 14; Layout.bottomMargin: 12; Layout.leftMargin: 16; Layout.rightMargin: 16
            spacing: 10

            RowLayout {
                Layout.fillWidth: true; spacing: 6
                Glyph { Layout.preferredWidth: 16; Layout.preferredHeight: 16; stroke: 1.8; path: Icons.sparkle; color: AppTheme.accent }
                Label {
                    Layout.fillWidth: true; text: qsTr("Companion"); color: AppTheme.ink1
                    font.pixelSize: 14; font.weight: Font.DemiBold; elide: Text.ElideRight
                }
                Rectangle {
                    id: modePill; visible: !panel.choosing
                    implicitHeight: 24; implicitWidth: modeRow.implicitWidth + 4
                    radius: Ui.radius(12, AppTheme.radius); color: Ui.tint(AppTheme.ink1, 0.06)
                    Rectangle {
                        x: modeRow.x + (AppCompanion.studyMode ? studyBtn.x : storyBtn.x)
                        y: 2; width: AppCompanion.studyMode ? studyBtn.width : storyBtn.width; height: modePill.height - 4
                        radius: Ui.radius(10, AppTheme.radius); color: Ui.tint(AppTheme.ink1, 0.14)
                        Behavior on x { enabled: !AppTheme.reducedMotion; NumberAnimation { duration: 150; easing.type: Easing.OutCubic } }
                        Behavior on width { enabled: !AppTheme.reducedMotion; NumberAnimation { duration: 150; easing.type: Easing.OutCubic } }
                    }
                    Row {
                        id: modeRow; x: 2; height: modePill.height
                        ModeBtn {
                            id: storyBtn; height: modeRow.height; text: qsTr("Story")
                            activeMode: !AppCompanion.studyMode; Accessible.name: qsTr("Story mode")
                            tip: qsTr("Story mode · spoiler-free reading, recaps & characters")
                            onClicked: AppCompanion.readingMode = "fiction"
                        }
                        ModeBtn {
                            id: studyBtn; height: modeRow.height; text: qsTr("Study")
                            activeMode: AppCompanion.studyMode; Accessible.name: qsTr("Study mode")
                            tip: qsTr("Study mode · whole document, structured brief & notation glossary")
                            onClicked: AppCompanion.readingMode = "study"
                        }
                    }
                }
                IconButton {
                    visible: !panel.choosing && panel.tab === "ask" && AppCompanion.conversation.length > 0 && !AppCompanion.busy
                    implicitWidth: 28; implicitHeight: 28; glyph: Icons.plus
                    tone: panel.clearConfirmOpen ? AppTheme.accentInk : AppTheme.ink3
                    tip: qsTr("New conversation"); Accessible.role: Accessible.Button
                    onClicked: panel.clearConfirmOpen = !panel.clearConfirmOpen
                }
                IconButton {
                    implicitWidth: 28; implicitHeight: 28; glyph: Icons.close; tone: AppTheme.ink3
                    tip: qsTr("Close companion (C)"); Accessible.role: Accessible.Button
                    onClicked: panel.close()
                }
            }

            Segmented {
                visible: !panel.choosing; Layout.fillWidth: true; Layout.preferredHeight: 30; compact: true
                Accessible.name: qsTr("Companion tabs")
                model: {
                    const tabs = AppCompanion.studyMode
                        ? [{ value: "ask", label: qsTr("Ask") }, { value: "recap", label: qsTr("Brief") }, { value: "whoswho", label: qsTr("Glossary") }]
                        : [{ value: "ask", label: qsTr("Ask") }, { value: "recap", label: qsTr("Previously") }, { value: "whoswho", label: qsTr("Who's who") }]
                    if (panel.showPicturesTab) tabs.push({ value: "pictures", label: qsTr("Pictures") })
                    if (panel.selectionFeature) tabs.push({ value: "selection", label: panel.featureName })
                    return tabs
                }
                current: panel.tab
                onActivated: (value) => panel.showTab(value)
            }

            RowLayout {
                visible: !panel.choosing; Layout.fillWidth: true; spacing: 6
                Glyph {
                    Layout.preferredWidth: 14; Layout.preferredHeight: 14; stroke: 1.9
                    path: panel.effectiveTrustScope === "shelf" ? Icons.books
                        : panel.effectiveTrustScope === "book" ? Icons.bookOpen : Icons.shieldCheck
                    color: panel.effectiveTrustScope === "upto" ? AppTheme.positive : AppTheme.accentInk
                }
                Label {
                    Layout.fillWidth: true; text: panel.trustScopeText
                    color: AppTheme.ink3; font.pixelSize: 12; elide: Text.ElideRight
                    HoverHandler { id: trustHover }
                    ToolTip.visible: trustHover.hovered; ToolTip.delay: 450; ToolTip.text: panel.trustScopeTooltip
                }
                ProviderPill {
                    id: providerPill
                    where: panel.headerWhere; text: panel.headerWhereLabel; interactive: true
                    Accessible.role: Accessible.Button
                    Accessible.name: qsTr("AI provider: %1. Open Intelligence settings").arg(panel.headerWhereLabel)
                    onClicked: panel.showAiSettingsRequested()
                    ToolTip.visible: providerPill.hovered; ToolTip.delay: 450
                    ToolTip.text: {
                        const base = panel.tab === "pictures"
                            ? (AppIllustrator.available && AppIllustrator.budgetOk ? AppIllustrator.where : AppIllustrator.unavailableReason)
                            : AppAi.whereFor(panel.routeFeature)
                        return base ? qsTr("%1 · Open Intelligence settings").arg(base) : qsTr("Open Intelligence settings")
                    }
                }
            }
        }
        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: AppTheme.hairline }

        // --- Lazily loaded active body (chooser or one of 5 tabs) ----------
        Item {
            Layout.fillWidth: true; Layout.fillHeight: true

            Loader {
                id: chooserLoader; anchors.fill: parent
                active: panel.open && panel.choosing; visible: chooserLoader.active
                sourceComponent: Flickable {
                    id: chooserFlick; clip: true; contentHeight: chooserItem.implicitHeight + 36
                    boundsBehavior: Flickable.StopAtBounds; maximumFlickVelocity: 4500; flickDeceleration: 2200; pixelAligned: true
                    ScrollBar.vertical: ScrollBar {}
                    SmoothWheel { stepSize: 115 }
                    CompanionChooser {
                        id: chooserItem; x: 16; y: 20; width: chooserFlick.width - 32; look: panel.look
                        scopeDescription: panel.effectiveTrustScope === "upto" ? "" : panel.trustScopeTooltip
                        onNotNow: { companionChoice.notNow = true; panel.close() }
                        onToastMessage: (message) => panel.toastMessage(message)
                    }
                }
            }

            Loader {
                id: askLoader; anchors.fill: parent
                active: panel.open && !panel.choosing && panel.tab === "ask"; visible: askLoader.active
                onLoaded: {
                    const askTab = askLoader.item as CompanionAskTab
                    if (!askTab) return
                    if (panel.pendingDraft !== "") {
                        const draft = panel.pendingDraft; panel.pendingDraft = ""
                        askTab.setDraft(draft)
                    }
                    if (panel.pendingFocusComposer) {
                        panel.pendingFocusComposer = false; askTab.focusComposer()
                    }
                }
                sourceComponent: CompanionAskTab {
                    notNow: companionChoice.notNow; clearConfirmOpen: panel.clearConfirmOpen
                    throttledAnswer: panel.throttledAnswer; throttledRendered: panel.throttledRendered; throttledFormat: panel.throttledFormat
                    onJumpRequested: (chapter, offset) => panel.jumpRequested(chapter, offset)
                    onSaveAsNote: (quote, note) => panel.saveAsNote(quote, note)
                    onShowAiSettingsRequested: panel.showAiSettingsRequested()
                    onChooseWhereRequested: companionChoice.notNow = false
                    onToastMessage: (message) => panel.toastMessage(message)
                    onClearConfirmClosed: panel.clearConfirmOpen = false
                    onCloseRequested: panel.close()
                }
            }

            Loader {
                id: recapLoader; anchors.fill: parent
                active: panel.open && !panel.choosing && panel.tab === "recap"; visible: recapLoader.active
                sourceComponent: CompanionRecapTab {
                    throttledAnswer: panel.throttledAnswer; throttledRendered: panel.throttledRendered; throttledFormat: panel.throttledFormat
                    onSaveAsNote: (quote, note) => panel.saveAsNote(quote, note)
                    onShowAiSettingsRequested: panel.showAiSettingsRequested()
                    onChooseWhereRequested: companionChoice.notNow = false
                    onToastMessage: (message) => panel.toastMessage(message)
                }
            }

            Loader {
                id: selectionLoader; anchors.fill: parent
                active: panel.open && !panel.choosing && panel.tab === "selection"; visible: selectionLoader.active
                sourceComponent: CompanionSelectionTab {
                    throttledAnswer: panel.throttledAnswer; throttledRendered: panel.throttledRendered; throttledFormat: panel.throttledFormat
                    onSaveAsNote: (quote, note) => panel.saveAsNote(quote, note)
                    onShowAiSettingsRequested: panel.showAiSettingsRequested()
                    onToastMessage: (message) => panel.toastMessage(message)
                    onAskFollowUp: (subject) => panel.askAboutSelection(subject)
                }
            }

            Loader {
                id: picturesLoader; anchors.fill: parent
                active: panel.open && !panel.choosing && panel.showPicturesTab && panel.tab === "pictures"; visible: picturesLoader.active
                sourceComponent: CompanionPicturesTab {
                    onJumpRequested: (chapter, offset) => panel.jumpRequested(chapter, offset)
                    onShowAiSettingsRequested: panel.showAiSettingsRequested()
                }
            }

            Loader {
                id: whosWhoLoader; anchors.fill: parent
                active: panel.open && !panel.choosing && panel.tab === "whoswho"; visible: whosWhoLoader.active
                sourceComponent: CompanionWhosWhoTab {
                    onJumpRequested: (chapter, offset) => panel.jumpRequested(chapter, offset)
                    onShowAiSettingsRequested: panel.showAiSettingsRequested()
                    onChooseWhereRequested: companionChoice.notNow = false
                }
            }
        }
    }
}
