pragma ComponentBehavior: Bound

import QtQuick
import ClothboundCore
import "../audio"
import "../companion"

// Lazy-instantiated reading drawers, modals, and dimmed scrim shared across
// EPUB and PDF sessions so cold reader startup stays lean and closed panels
// unload cleanly once their exit transitions settle.
Item {
    id: root

    property var look
    property var activeSettings
    property bool pdf: false
    property var pdfSurface: null
    property Item readingStage: null
    property var toastHost: null
    property bool debugModeEnabled: false

    readonly property alias contents: contents
    readonly property alias voicePanel: voicePanel
    readonly property alias appearance: appearance
    readonly property alias noteEditor: noteEditor
    readonly property alias companionPanel: companionPanel
    readonly property alias marksPanel: marksPanel
    readonly property alias searchBar: searchBar
    readonly property alias goTo: goTo

    signal focusPageRequested()
    signal goToRequested(var target)
    signal sampleTextRequested(var callback)
    signal startListeningRequested()
    signal appearanceSettingChanged(string key, var value)
    signal pdfFitChosen(string mode)
    signal bookOverrideToggled(bool enabled)
    signal saveAsNoteRequested(string quote, string note)
    signal searchHitJumped(var hit)
    signal showSettingsRequested(string section)
    signal toastMessage(string message, string actionText, var actionCallback)

    Loader {
        id: contents
        property bool wantOpen: false
        property bool animatingOut: false
        active: wantOpen || animatingOut
        readonly property ContentsPanel loaded: item as ContentsPanel
        readonly property bool open: loaded ? loaded.open : false
        readonly property bool resizing: loaded ? loaded.resizing : false
        width: loaded ? loaded.width : 0
        Timer {
            id: contentsUnload
            interval: 0
            repeat: false
            onTriggered: {
                if (!contents.loaded || !contents.loaded.open) {
                    contents.animatingOut = contents.loaded !== null && contents.loaded.visible
                    contents.wantOpen = false
                }
            }
        }
        Connections {
            target: contents.loaded
            enabled: contents.loaded !== null
            function onVisibleChanged() {
                if (!contents.wantOpen && contents.animatingOut && contents.loaded && !contents.loaded.visible)
                    contentsUnload.restart()
            }
        }
        function show() {
            contentsUnload.stop()
            contents.wantOpen = true
            contents.animatingOut = false
            if (contents.loaded)
                contents.loaded.show()
        }
        function close() {
            if (contents.loaded)
                contents.loaded.close()
            if (contents.wantOpen || contents.animatingOut)
                contentsUnload.restart()
        }
        sourceComponent: ContentsPanel {
            parent: root
            z: 10
            height: root.height
            look: root.look
            onClosed: {
                contentsUnload.restart()
                root.focusPageRequested()
            }
            onChosen: (chapter, fragment) => root.goToRequested({ chapter: chapter, fragment: fragment, instant: true })
        }
    }

    Loader {
        id: voicePanel
        property bool wantOpen: false
        property bool animatingOut: false
        active: wantOpen || animatingOut
        readonly property VoicePanel loaded: item as VoicePanel
        readonly property bool open: loaded ? loaded.open : false
        Timer {
            id: voicePanelUnload
            interval: 0
            repeat: false
            onTriggered: {
                if (!voicePanel.loaded || !voicePanel.loaded.open) {
                    voicePanel.animatingOut = voicePanel.loaded !== null && voicePanel.loaded.visible
                    voicePanel.wantOpen = false
                }
            }
        }
        Connections {
            target: voicePanel.loaded
            enabled: voicePanel.loaded !== null
            function onVisibleChanged() {
                if (!voicePanel.wantOpen && voicePanel.animatingOut && voicePanel.loaded && !voicePanel.loaded.visible)
                    voicePanelUnload.restart()
            }
        }
        function show(openOffline) {
            voicePanelUnload.stop()
            voicePanel.wantOpen = true
            voicePanel.animatingOut = false
            if (voicePanel.loaded)
                voicePanel.loaded.show(!!openOffline)
        }
        function close() {
            if (voicePanel.loaded)
                voicePanel.loaded.close()
            if (voicePanel.wantOpen || voicePanel.animatingOut)
                voicePanelUnload.restart()
        }
        sourceComponent: VoicePanel {
            id: voicePanelInner
            parent: root
            z: 12
            height: root.height
            look: root.look
            onClosed: {
                voicePanelUnload.restart()
                root.focusPageRequested()
            }
            onSampleWanted: root.sampleTextRequested(function(text) {
                if (!voicePanel.loaded)
                    return
                voicePanel.loaded.sample = text || ""
                if (root.debugModeEnabled)
                    console.log("voice sample:", voicePanel.loaded.sample)
            })
            onListenRequested: {
                voicePanelInner.close()
                root.startListeningRequested()
            }
            onShowSettingsRequested: (section) => root.showSettingsRequested(section)
            onToastMessage: (msg) => root.toastMessage(msg, "", null)
        }
    }

    Loader {
        id: appearance
        property bool wantOpen: false
        property bool animatingOut: false
        active: wantOpen || animatingOut
        readonly property AppearancePanel loaded: item as AppearancePanel
        readonly property bool open: loaded ? loaded.open : false
        readonly property bool resizing: loaded ? loaded.resizing : false
        width: loaded ? loaded.width : 0
        Timer {
            id: appearanceUnload
            interval: 0
            repeat: false
            onTriggered: {
                if (!appearance.loaded || !appearance.loaded.open) {
                    appearance.animatingOut = appearance.loaded !== null && appearance.loaded.visible
                    appearance.wantOpen = false
                }
            }
        }
        Connections {
            target: appearance.loaded
            enabled: appearance.loaded !== null
            function onVisibleChanged() {
                if (!appearance.wantOpen && appearance.animatingOut && appearance.loaded && !appearance.loaded.visible)
                    appearanceUnload.restart()
            }
        }
        function show() {
            appearanceUnload.stop()
            appearance.wantOpen = true
            appearance.animatingOut = false
            if (appearance.loaded)
                appearance.loaded.show()
        }
        function close() {
            if (appearance.loaded)
                appearance.loaded.close()
            if (appearance.wantOpen || appearance.animatingOut)
                appearanceUnload.restart()
        }
        sourceComponent: AppearancePanel {
            parent: root
            z: 10
            height: root.height
            look: root.look
            settings: root.activeSettings
            pdf: root.pdf
            pdfSurface: root.pdfSurface
            bookOverride: AppReader.bookAppearanceOverride
            onClosed: {
                appearanceUnload.restart()
                root.focusPageRequested()
            }
            onSettingChanged: (key, value) => root.appearanceSettingChanged(key, value)
            onPdfFitChosen: (mode) => root.pdfFitChosen(mode)
            onBookOverrideToggled: (enabled) => root.bookOverrideToggled(enabled)
        }
    }

    Loader {
        id: noteEditor
        property bool wantOpen: false
        property bool animatingOut: false
        active: wantOpen || animatingOut
        readonly property NoteEditor loaded: item as NoteEditor
        readonly property bool open: loaded ? loaded.open : false
        Timer {
            id: noteEditorUnload
            interval: 0
            repeat: false
            onTriggered: {
                if (!noteEditor.loaded || !noteEditor.loaded.open) {
                    noteEditor.animatingOut = noteEditor.loaded !== null && noteEditor.loaded.visible
                    noteEditor.wantOpen = false
                }
            }
        }
        Connections {
            target: noteEditor.loaded
            enabled: noteEditor.loaded !== null
            function onVisibleChanged() {
                if (!noteEditor.wantOpen && noteEditor.animatingOut && noteEditor.loaded && !noteEditor.loaded.visible)
                    noteEditorUnload.restart()
            }
        }
        function show(id) {
            noteEditorUnload.stop()
            noteEditor.wantOpen = true
            noteEditor.animatingOut = false
            if (noteEditor.loaded)
                noteEditor.loaded.show(id)
        }
        function close() {
            if (noteEditor.loaded)
                noteEditor.loaded.close()
            if (noteEditor.wantOpen || noteEditor.animatingOut)
                noteEditorUnload.restart()
        }
        sourceComponent: NoteEditor {
            parent: root
            anchors.centerIn: root
            z: 14
            onClosed: {
                noteEditorUnload.restart()
                root.focusPageRequested()
            }
            look: root.look
        }
    }

    Loader {
        id: companionPanel
        property bool wantOpen: false
        property bool animatingOut: false
        active: wantOpen || animatingOut
        readonly property CompanionPanel loaded: item as CompanionPanel
        readonly property bool open: loaded ? loaded.open : false
        readonly property bool settledOpen: loaded ? loaded.settledOpen : false
        readonly property bool sliding: loaded ? loaded.sliding : false
        readonly property real slideProgress: loaded ? loaded.slideProgress : 0
        readonly property bool resizing: loaded ? loaded.resizing : false
        width: loaded ? loaded.width : 0
        property bool pendingOpen: false
        property string pendingTab: "ask"
        property bool pendingFocus: false
        Timer {
            id: companionDeferredShow
            interval: 0
            repeat: false
            onTriggered: {
                if (companionPanel.pendingOpen && companionPanel.loaded) {
                    companionPanel.pendingOpen = false
                    companionPanel.loaded.show(companionPanel.pendingTab, companionPanel.pendingFocus)
                }
            }
        }
        Timer {
            id: companionUnload
            interval: 0
            repeat: false
            onTriggered: {
                if (!companionPanel.pendingOpen && (!companionPanel.loaded || !companionPanel.loaded.open)) {
                    companionPanel.animatingOut = companionPanel.loaded !== null && companionPanel.loaded.visible
                    companionPanel.wantOpen = false
                }
            }
        }
        Connections {
            target: companionPanel.loaded
            enabled: companionPanel.loaded !== null
            function onVisibleChanged() {
                if (!companionPanel.wantOpen && companionPanel.animatingOut && companionPanel.loaded && !companionPanel.loaded.visible)
                    companionUnload.restart()
            }
        }
        function show(tab, focusInput) {
            companionUnload.stop()
            const alreadyLoaded = companionPanel.active && companionPanel.loaded !== null
            companionPanel.wantOpen = true
            companionPanel.animatingOut = false
            if (alreadyLoaded) {
                companionDeferredShow.stop()
                companionPanel.pendingOpen = false
                companionPanel.loaded.show(tab, !!focusInput)
                return
            }
            companionPanel.pendingTab = tab || "ask"
            companionPanel.pendingFocus = !!focusInput
            companionPanel.pendingOpen = true
            // Start the first slide-in on the next frame so initial QML
            // instantiation never eats the beginning of the slide animation.
            companionDeferredShow.restart()
        }
        function close() {
            companionDeferredShow.stop()
            companionPanel.pendingOpen = false
            if (companionPanel.loaded)
                companionPanel.loaded.close()
            if (companionPanel.wantOpen || companionPanel.animatingOut)
                companionUnload.restart()
        }
        sourceComponent: CompanionPanel {
            parent: root
            z: 10
            height: root.height
            look: root.look
            onClosed: {
                companionUnload.restart()
                root.focusPageRequested()
            }
            onJumpRequested: (chapter, offset) => root.goToRequested({ chapter: chapter, offset: offset, instant: true })
            onSaveAsNote: (quote, note) => root.saveAsNoteRequested(quote, note)
            onShowAiSettingsRequested: root.showSettingsRequested("intelligence")
            onToastMessage: (msg) => root.toastMessage(msg, "", null)
        }
    }

    Loader {
        id: marksPanel
        property bool wantOpen: false
        property bool animatingOut: false
        active: wantOpen || animatingOut
        readonly property MarksPanel loaded: item as MarksPanel
        readonly property bool open: loaded ? loaded.open : false
        readonly property bool resizing: loaded ? loaded.resizing : false
        width: loaded ? loaded.width : 0
        Timer {
            id: marksPanelUnload
            interval: 0
            repeat: false
            onTriggered: {
                if (!marksPanel.loaded || !marksPanel.loaded.open) {
                    marksPanel.animatingOut = marksPanel.loaded !== null && marksPanel.loaded.visible
                    marksPanel.wantOpen = false
                }
            }
        }
        Connections {
            target: marksPanel.loaded
            enabled: marksPanel.loaded !== null
            function onVisibleChanged() {
                if (!marksPanel.wantOpen && marksPanel.animatingOut && marksPanel.loaded && !marksPanel.loaded.visible)
                    marksPanelUnload.restart()
            }
        }
        function show() {
            marksPanelUnload.stop()
            marksPanel.wantOpen = true
            marksPanel.animatingOut = false
            if (marksPanel.loaded)
                marksPanel.loaded.show()
        }
        function close() {
            if (marksPanel.loaded)
                marksPanel.loaded.close()
            if (marksPanel.wantOpen || marksPanel.animatingOut)
                marksPanelUnload.restart()
        }
        sourceComponent: MarksPanel {
            parent: root
            z: 10
            height: root.height
            look: root.look
            toastHost: root.toastHost
            onClosed: {
                marksPanelUnload.restart()
                root.focusPageRequested()
            }
            onChosen: (chapter, offset) => root.goToRequested({ chapter: chapter, offset: offset, instant: true })
            onToastMessage: (msg, actionText, actionCb) => root.toastMessage(msg, actionText, actionCb)
        }
    }

    Loader {
        id: searchBar
        property bool wantOpen: false
        property bool animatingOut: false
        active: wantOpen || animatingOut
        readonly property SearchBar loaded: item as SearchBar
        readonly property bool open: loaded ? loaded.open : false
        readonly property bool editing: loaded ? loaded.editing : false
        Timer {
            id: searchBarUnload
            interval: 0
            repeat: false
            onTriggered: {
                if (!searchBar.loaded || !searchBar.loaded.open) {
                    searchBar.animatingOut = searchBar.loaded !== null && searchBar.loaded.visible
                    searchBar.wantOpen = false
                }
            }
        }
        Connections {
            target: searchBar.loaded
            enabled: searchBar.loaded !== null
            function onVisibleChanged() {
                if (!searchBar.wantOpen && searchBar.animatingOut && searchBar.loaded && !searchBar.loaded.visible)
                    searchBarUnload.restart()
            }
        }
        function show() {
            searchBarUnload.stop()
            searchBar.wantOpen = true
            searchBar.animatingOut = false
            if (searchBar.loaded)
                searchBar.loaded.show()
        }
        function close() {
            if (searchBar.loaded)
                searchBar.loaded.close()
            if (searchBar.wantOpen || searchBar.animatingOut)
                searchBarUnload.restart()
        }
        function next() {
            if (searchBar.loaded)
                searchBar.loaded.next()
        }
        function previous() {
            if (searchBar.loaded)
                searchBar.loaded.previous()
        }
        sourceComponent: SearchBar {
            parent: root
            anchors.horizontalCenter: root.readingStage ? root.readingStage.horizontalCenter : root.horizontalCenter
            y: 64
            z: 14
            onClosed: {
                searchBarUnload.restart()
                root.focusPageRequested()
            }
            look: root.look
            onJumped: (hit) => root.searchHitJumped(hit)
        }
    }

    Loader {
        id: goTo
        property bool wantOpen: false
        property bool animatingOut: false
        active: wantOpen || animatingOut
        readonly property GoToBox loaded: item as GoToBox
        readonly property bool open: loaded ? loaded.open : false
        Timer {
            id: goToUnload
            interval: 0
            repeat: false
            onTriggered: {
                if (!goTo.loaded || !goTo.loaded.open) {
                    goTo.animatingOut = goTo.loaded !== null && goTo.loaded.visible
                    goTo.wantOpen = false
                }
            }
        }
        Connections {
            target: goTo.loaded
            enabled: goTo.loaded !== null
            function onVisibleChanged() {
                if (!goTo.wantOpen && goTo.animatingOut && goTo.loaded && !goTo.loaded.visible)
                    goToUnload.restart()
            }
        }
        function show() {
            goToUnload.stop()
            goTo.wantOpen = true
            goTo.animatingOut = false
            if (goTo.loaded)
                goTo.loaded.show()
        }
        function close() {
            if (goTo.loaded)
                goTo.loaded.close()
            if (goTo.wantOpen || goTo.animatingOut)
                goToUnload.restart()
        }
        sourceComponent: GoToBox {
            parent: root
            anchors.horizontalCenter: root.readingStage ? root.readingStage.horizontalCenter : root.horizontalCenter
            y: 96
            z: 14
            onClosed: {
                goToUnload.restart()
                root.focusPageRequested()
            }
            look: root.look
            onGo: (target) => root.goToRequested(target)
        }
    }
}
