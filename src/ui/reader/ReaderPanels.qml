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
        property int openGen: 0
        active: wantOpen || (loaded !== null && loaded.visible)
        readonly property ContentsPanel loaded: item as ContentsPanel
        readonly property bool open: loaded ? loaded.open : false
        readonly property bool resizing: loaded ? loaded.resizing : false
        width: loaded ? loaded.width : 0
        function show() {
            openGen++
            wantOpen = true
            if (loaded)
                loaded.show()
        }
        function close() {
            const gen = openGen
            if (loaded)
                loaded.close()
            Qt.callLater(() => {
                if (contents && contents.openGen === gen && (!contents.loaded || !contents.loaded.open))
                    contents.wantOpen = false
            })
        }
        sourceComponent: ContentsPanel {
            parent: root
            z: 10
            height: root.height
            look: root.look
            onClosed: {
                const gen = contents.openGen
                Qt.callLater(() => {
                    if (contents && contents.openGen === gen && (!contents.loaded || !contents.loaded.open))
                        contents.wantOpen = false
                })
                root.focusPageRequested()
            }
            onChosen: (chapter, fragment) => root.goToRequested({ chapter: chapter, fragment: fragment, instant: true })
        }
    }

    Loader {
        id: voicePanel
        property bool wantOpen: false
        property int openGen: 0
        active: wantOpen || (loaded !== null && loaded.visible)
        readonly property VoicePanel loaded: item as VoicePanel
        readonly property bool open: loaded ? loaded.open : false
        function show(openOffline) {
            openGen++
            wantOpen = true
            if (loaded)
                loaded.show(!!openOffline)
        }
        function close() {
            const gen = openGen
            if (loaded)
                loaded.close()
            Qt.callLater(() => {
                if (voicePanel && voicePanel.openGen === gen && (!voicePanel.loaded || !voicePanel.loaded.open))
                    voicePanel.wantOpen = false
            })
        }
        sourceComponent: VoicePanel {
            id: voicePanelInner
            parent: root
            z: 12
            height: root.height
            look: root.look
            onClosed: {
                const gen = voicePanel.openGen
                Qt.callLater(() => {
                    if (voicePanel && voicePanel.openGen === gen && (!voicePanel.loaded || !voicePanel.loaded.open))
                        voicePanel.wantOpen = false
                })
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
        property int openGen: 0
        active: wantOpen || (loaded !== null && loaded.visible)
        readonly property AppearancePanel loaded: item as AppearancePanel
        readonly property bool open: loaded ? loaded.open : false
        readonly property bool resizing: loaded ? loaded.resizing : false
        width: loaded ? loaded.width : 0
        function show() {
            openGen++
            wantOpen = true
            if (loaded)
                loaded.show()
        }
        function close() {
            const gen = openGen
            if (loaded)
                loaded.close()
            Qt.callLater(() => {
                if (appearance && appearance.openGen === gen && (!appearance.loaded || !appearance.loaded.open))
                    appearance.wantOpen = false
            })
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
                const gen = appearance.openGen
                Qt.callLater(() => {
                    if (appearance && appearance.openGen === gen && (!appearance.loaded || !appearance.loaded.open))
                        appearance.wantOpen = false
                })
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
        property int openGen: 0
        active: wantOpen || (loaded !== null && loaded.visible)
        readonly property NoteEditor loaded: item as NoteEditor
        readonly property bool open: loaded ? loaded.open : false
        function show(id) {
            openGen++
            wantOpen = true
            if (loaded)
                loaded.show(id)
        }
        function close() {
            const gen = openGen
            if (loaded)
                loaded.close()
            Qt.callLater(() => {
                if (noteEditor && noteEditor.openGen === gen && (!noteEditor.loaded || !noteEditor.loaded.open))
                    noteEditor.wantOpen = false
            })
        }
        sourceComponent: NoteEditor {
            parent: root
            anchors.centerIn: root
            z: 14
            onClosed: {
                const gen = noteEditor.openGen
                Qt.callLater(() => {
                    if (noteEditor && noteEditor.openGen === gen && (!noteEditor.loaded || !noteEditor.loaded.open))
                        noteEditor.wantOpen = false
                })
                root.focusPageRequested()
            }
            look: root.look
        }
    }

    Loader {
        id: companionPanel
        property bool wantOpen: false
        property int openGen: 0
        active: wantOpen || (loaded !== null && loaded.visible)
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
        function show(tab, focusInput) {
            openGen++
            if (active && loaded) {
                pendingOpen = false
                wantOpen = true
                loaded.show(tab, !!focusInput)
                return
            }
            pendingTab = tab || "ask"
            pendingFocus = !!focusInput
            pendingOpen = true
            wantOpen = true
            // Start the first slide-in on the next frame so initial QML
            // instantiation never eats the beginning of the slide animation.
            const gen = openGen
            Qt.callLater(() => {
                if (companionPanel && companionPanel.openGen === gen && companionPanel.pendingOpen && companionPanel.loaded) {
                    companionPanel.pendingOpen = false
                    companionPanel.loaded.show(companionPanel.pendingTab, companionPanel.pendingFocus)
                }
            })
        }
        function close() {
            pendingOpen = false
            const gen = openGen
            if (loaded)
                loaded.close()
            Qt.callLater(() => {
                if (companionPanel && companionPanel.openGen === gen && (!companionPanel.loaded || !companionPanel.loaded.open))
                    companionPanel.wantOpen = false
            })
        }
        sourceComponent: CompanionPanel {
            parent: root
            z: 10
            height: root.height
            look: root.look
            onClosed: {
                const gen = companionPanel.openGen
                Qt.callLater(() => {
                    if (companionPanel && companionPanel.openGen === gen && (!companionPanel.loaded || !companionPanel.loaded.open))
                        companionPanel.wantOpen = false
                })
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
        property int openGen: 0
        active: wantOpen || (loaded !== null && loaded.visible)
        readonly property MarksPanel loaded: item as MarksPanel
        readonly property bool open: loaded ? loaded.open : false
        readonly property bool resizing: loaded ? loaded.resizing : false
        width: loaded ? loaded.width : 0
        function show() {
            openGen++
            wantOpen = true
            if (loaded)
                loaded.show()
        }
        function close() {
            const gen = openGen
            if (loaded)
                loaded.close()
            Qt.callLater(() => {
                if (marksPanel && marksPanel.openGen === gen && (!marksPanel.loaded || !marksPanel.loaded.open))
                    marksPanel.wantOpen = false
            })
        }
        sourceComponent: MarksPanel {
            parent: root
            z: 10
            height: root.height
            look: root.look
            toastHost: root.toastHost
            onClosed: {
                const gen = marksPanel.openGen
                Qt.callLater(() => {
                    if (marksPanel && marksPanel.openGen === gen && (!marksPanel.loaded || !marksPanel.loaded.open))
                        marksPanel.wantOpen = false
                })
                root.focusPageRequested()
            }
            onChosen: (chapter, offset) => root.goToRequested({ chapter: chapter, offset: offset, instant: true })
            onToastMessage: (msg, actionText, actionCb) => root.toastMessage(msg, actionText, actionCb)
        }
    }

    Loader {
        id: searchBar
        property bool wantOpen: false
        property int openGen: 0
        active: wantOpen || (loaded !== null && loaded.visible)
        readonly property SearchBar loaded: item as SearchBar
        readonly property bool open: loaded ? loaded.open : false
        readonly property bool editing: loaded ? loaded.editing : false
        function show() {
            openGen++
            wantOpen = true
            if (loaded)
                loaded.show()
        }
        function close() {
            const gen = openGen
            if (loaded)
                loaded.close()
            Qt.callLater(() => {
                if (searchBar && searchBar.openGen === gen && (!searchBar.loaded || !searchBar.loaded.open))
                    searchBar.wantOpen = false
            })
        }
        function next() {
            if (loaded)
                loaded.next()
        }
        function previous() {
            if (loaded)
                loaded.previous()
        }
        sourceComponent: SearchBar {
            parent: root
            anchors.horizontalCenter: root.readingStage ? root.readingStage.horizontalCenter : root.horizontalCenter
            y: 64
            z: 14
            onClosed: {
                const gen = searchBar.openGen
                Qt.callLater(() => {
                    if (searchBar && searchBar.openGen === gen && (!searchBar.loaded || !searchBar.loaded.open))
                        searchBar.wantOpen = false
                })
                root.focusPageRequested()
            }
            look: root.look
            onJumped: (hit) => root.searchHitJumped(hit)
        }
    }

    Loader {
        id: goTo
        property bool wantOpen: false
        property int openGen: 0
        active: wantOpen || (loaded !== null && loaded.visible)
        readonly property GoToBox loaded: item as GoToBox
        readonly property bool open: loaded ? loaded.open : false
        function show() {
            openGen++
            wantOpen = true
            if (loaded)
                loaded.show()
        }
        function close() {
            const gen = openGen
            if (loaded)
                loaded.close()
            Qt.callLater(() => {
                if (goTo && goTo.openGen === gen && (!goTo.loaded || !goTo.loaded.open))
                    goTo.wantOpen = false
            })
        }
        sourceComponent: GoToBox {
            parent: root
            anchors.horizontalCenter: root.readingStage ? root.readingStage.horizontalCenter : root.horizontalCenter
            y: 96
            z: 14
            onClosed: {
                const gen = goTo.openGen
                Qt.callLater(() => {
                    if (goTo && goTo.openGen === gen && (!goTo.loaded || !goTo.loaded.open))
                        goTo.wantOpen = false
                })
                root.focusPageRequested()
            }
            look: root.look
            onGo: (target) => root.goToRequested(target)
        }
    }
}
