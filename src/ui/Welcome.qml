pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Shapes
import ClothboundCore
import "components"

import "components/Icons.js" as Icons
import "components/Ui.js" as Ui

// First-launch 800×480 split welcome dialog: a 320 px warm paper illustration
// pane on the left for all three steps, and Literata 30 px titles, tactile
// keycaps, and ghost Skip / secondary action / primary CTA on the right.
// Also serves the version-keyed post-update "What's new" card.
FocusScope {
    id: welcome

    property bool open: false
    // "welcome" or "whatsnew".
    property string mode: "welcome"
    property int page: 0
    property bool awaitingFolderPick: false

    signal closed()
    signal addBooks()
    signal browseCatalogs()
    signal addFromUrl()
    signal showIntelligence()

    readonly property var pages: [
        {
            kicker: qsTr("Welcome"),
            title: qsTr("Your books, and a calm page to read them on"),
            lead: qsTr("EPUB and PDF in one library. Clothbound only reads your files; it never changes them."),
            points: [
                { key: "+", text: qsTr("Add the folder your books live in. New ones there join by themselves.") },
                { key: "⇧", text: qsTr("Or drop books and folders anywhere on the window.") }
            ],
            action: qsTr("Add a folder…")
        },
        {
            kicker: qsTr("Read, and listen"),
            title: qsTr("Turn the page, or let it be read to you"),
            lead: qsTr("Everything works from the keyboard, and with a mouse or touchpad too."),
            points: [
                { key: "Space", text: qsTr("Next page. Select words to highlight, note or look them up.") },
                { key: "P", text: qsTr("Read aloud from here, the sentence shown as it's read. A free voice is made on this computer.") },
                { key: "?", text: qsTr("Every key, wherever you are.") }
            ],
            action: ""
        },
        {
            kicker: qsTr("Going further"),
            title: qsTr("A companion that never reads ahead"),
            lead: qsTr("Ask about the book, recap where you left off, see who's who. With Cloud AI and your own key, or a model on this computer."),
            points: [
                { key: "C", text: qsTr("Open the companion. It knows the book only up to your page.") },
                { key: "✦", text: qsTr("Settings › Intelligence sets up a model here, or connects OpenAI, Anthropic, Gemini, or OpenRouter.") }
            ],
            action: qsTr("Set up Intelligence")
        }
    ]

    readonly property var releaseHighlights: ({
        "0.7.1": [
            qsTr("PDF page turns keep your view in place."),
            qsTr("Sync protects drafts and leaves damaged backups intact."),
            qsTr("Go back without losing later conversations."),
            qsTr("Choose OpenAI or Gemini for illustrations.")
        ],
        "0.7.0": [
            qsTr("ElevenLabs cloud voices: low-latency PCM streaming, Multilingual v2, Eleven v3, and Flash v2.5, plus multi-preview Voice Designer."),
            qsTr("OpenAI cloud voices: 13 expressive voices including Marin and Cedar, real-time PCM streaming, and custom persona Voice Designer."),
            qsTr("Decoupled Cloud Text & Cloud Voices: pair any text provider (such as Anthropic or local Ollama) with OpenAI, ElevenLabs, or Gemini narration."),
            qsTr("Full-cast narration across four voice families: assign distinct character voices from built-in Kokoro, OpenAI, ElevenLabs, or Gemini."),
            qsTr("Invisible per-book Visual Bible for Illustrations: books automatically keep a consistent era, palette, art style, and character likeness across scenes.")
        ],
        "0.6.0": [
            qsTr("Unified Cloud AI: connect OpenAI, Anthropic, Gemini, or OpenRouter with your own key, or run models privately on this computer."),
            qsTr("Offline narration pre-download & M4B audiobook export directly from the Narrator panel (V), plus Flatpak-safe save pickers."),
            qsTr("Inline non-destructive metadata & custom cover editing in Book Details, plus browser-capture confirmation for clothbound:// links."),
            qsTr("Portable folder backup & sync (Syncthing, Nextcloud, Git) with optional KOReader sidecar bridge and Obsidian vault export."),
            qsTr("Native C++ AOT QML compilation, faster virtualized lists, dark-styled PDF cover cards, and RTL layout polish.")
        ],
        "0.5.2": [
            qsTr("Unified Cloud AI support (OpenAI, Anthropic, Gemini, OpenRouter) alongside local Ollama and LM Studio servers."),
            qsTr("Offline narration pre-download & M4B audiobook export in the Narrator panel (V), plus inline metadata & custom cover editing."),
            qsTr("Portable folder backup & sync (Syncthing, Nextcloud, Git) with opt-in KOReader sidecar bridge and Obsidian vault export."),
            qsTr("Add from URL (Ctrl+Shift+U) with browser-capture confirmation and OPDS catalogs (Ctrl+Shift+O)."),
            qsTr("Adaptive Story & Study Companion (C) with Smart Scope, offline LaTeX math, spoken replies, and visual PDF Snip & Explain (X).")
        ]
    })

    function hasHighlightsFor(ver) {
        const key = String(ver || "").trim()
        return key !== "" && !!releaseHighlights[key] && releaseHighlights[key].length > 0
    }

    readonly property var activeHighlights: {
        const key = String(AppRuntime.version || "").trim()
        if (releaseHighlights[key] && releaseHighlights[key].length > 0)
            return releaseHighlights[key]
        const keys = Object.keys(releaseHighlights)
        return keys.length > 0 ? releaseHighlights[keys[0]] : []
    }

    function show(which) {
        mode = which
        page = 0
        awaitingFolderPick = false
        open = true
        forceActiveFocus()
    }
    function close() {
        if (!open)
            return
        awaitingFolderPick = false
        open = false
        closed()
    }
    function next() {
        if (mode === "welcome" && page < pages.length - 1)
            page++
        else
            close()
    }

    // Advance Step 0 only after the user actually chooses one or more folders
    // in the portal picker (never advancing if the picker was cancelled).
    Connections {
        target: AppPicker
        function onChosen(urls) {
            if (welcome.open && welcome.mode === "welcome" && welcome.page === 0 && welcome.awaitingFolderPick) {
                welcome.awaitingFolderPick = false
                if (urls && urls.length > 0)
                    welcome.next()
            }
        }
        function onFailed(message) {
            welcome.awaitingFolderPick = false
        }
    }

    visible: opacity > 0
    opacity: open ? 1 : 0
    Behavior on opacity { NumberAnimation { duration: AppTheme.reducedMotion ? 0 : 150; easing.type: Easing.OutCubic } }
    Accessible.role: Accessible.Dialog
    Accessible.name: card.current ? card.current.title : qsTr("What's new")

    Keys.onEscapePressed: welcome.close()
    Keys.onReturnPressed: welcome.next()
    Keys.onEnterPressed: welcome.next()
    Keys.onSpacePressed: welcome.next()
    Keys.onRightPressed: welcome.next()
    Keys.onLeftPressed: if (welcome.page > 0) welcome.page--

    // Scrim
    Rectangle {
        anchors.fill: parent
        color: AppTheme.scrim
        MouseArea { anchors.fill: parent; acceptedButtons: Qt.AllButtons; onWheel: (wheel) => wheel.accepted = true }
    }

    // Floating modal frame with soft shadow.
    Item {
        id: frame
        anchors.centerIn: parent
        readonly property bool split: welcome.mode === "welcome" && parent.width >= 760
        width: split ? Math.min(800, parent.width - 48) : Math.min(560, parent.width - 48)
        height: split ? Math.min(480, parent.height - 48)
                      : Math.min(parent.height - 48, Math.max(400, copyBody.implicitHeight + footer.implicitHeight + 92))
        scale: welcome.open || AppTheme.reducedMotion ? 1.0 : 0.98
        Behavior on scale {
            enabled: !AppTheme.reducedMotion
            NumberAnimation { duration: 180; easing.type: Easing.OutQuart }
        }

        // Soft layered modal shadow (works identically in rounded and sharp modes).
        Repeater {
            model: [
                { spread: 2, yOff: 4, alpha: 0.28 },
                { spread: 6, yOff: 9, alpha: 0.16 },
                { spread: 12, yOff: 15, alpha: 0.08 }
            ]
            Rectangle {
                id: shadowLayer
                required property var modelData
                x: -shadowLayer.modelData.spread
                y: shadowLayer.modelData.yOff
                width: frame.width + shadowLayer.modelData.spread * 2
                height: frame.height + shadowLayer.modelData.spread
                radius: card.radius > 0 ? card.radius + shadowLayer.modelData.spread : 0
                color: AppTheme.shadow
                opacity: shadowLayer.modelData.alpha
            }
        }

        Rectangle {
            id: card
            anchors.fill: parent
            radius: Ui.radius(16, AppTheme.radius)
            color: AppTheme.raised
            border.width: 1
            border.color: Ui.tint(AppTheme.ink1, 0.09)
            clip: true

            readonly property var current: welcome.mode === "welcome" ? welcome.pages[welcome.page] : null

            RowLayout {
                anchors.fill: parent
                anchors.margins: 1
                spacing: 0

                // --- Left 320 px warm paper illustration pane ------------
                Rectangle {
                    id: artPane
                    visible: frame.split
                    Layout.preferredWidth: 319
                    Layout.fillHeight: true
                    radius: card.radius > 0 ? Math.max(0, card.radius - 1) : 0
                    color: "#F6F1E7"
                    clip: true

                    // Keep the seam with the right column crisp while matching left outer corners.
                    Rectangle {
                        visible: artPane.radius > 0
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                        width: artPane.radius
                        color: artPane.color
                    }

                    // Step 0: Clothbound hardcover volume over warm cream leaf with silk ribbon bookmark.
                    Item {
                        anchors.fill: parent
                        visible: welcome.page === 0

                        // Warm cream leaf peeking behind the hardcover.
                        Rectangle {
                            x: 72
                            y: 96
                            width: 170
                            height: 230
                            radius: 3
                            color: "#FDFBF6"
                            rotation: -5
                            Rectangle {
                                z: -1
                                anchors.fill: parent
                                anchors.topMargin: 10
                                anchors.margins: -3
                                radius: 5
                                color: Qt.rgba(60 / 255, 40 / 255, 10 / 255, 0.14)
                            }
                        }

                        // Front clothbound hardcover book with bound spine & silk ribbon.
                        Item {
                            x: 84
                            y: 106
                            width: 170
                            height: 230

                            Rectangle {
                                anchors.fill: parent
                                anchors.topMargin: 10
                                anchors.margins: -3
                                radius: 7
                                color: Qt.rgba(60 / 255, 40 / 255, 10 / 255, 0.18)
                            }

                            // Silk swallowtail bookmark ribbon emerging beneath the text block.
                            Shape {
                                x: 112
                                y: 214
                                width: 22
                                height: 34
                                preferredRendererType: Shape.CurveRenderer
                                ShapePath {
                                    strokeWidth: 0
                                    fillColor: AppTheme.accent
                                    PathSvg { path: "M0 0 H22 V32 L11 23 L0 32 Z" }
                                }
                            }

                            // Woven indigo hardcover board.
                            Rectangle {
                                anchors.fill: parent
                                radius: 6
                                color: "#2C3E63"
                                border.width: 1
                                border.color: "#1E2C47"
                                clip: true

                                // Stitched dark-cloth spine panel.
                                Rectangle {
                                    anchors.top: parent.top
                                    anchors.bottom: parent.bottom
                                    anchors.left: parent.left
                                    width: 24
                                    color: "#1F2D49"
                                    Rectangle {
                                        anchors.right: parent.right
                                        anchors.top: parent.top
                                        anchors.bottom: parent.bottom
                                        width: 1
                                        color: Qt.rgba(1, 1, 1, 0.14)
                                    }
                                }

                                // Debossed cover frame and gilt title rules.
                                Rectangle {
                                    anchors.fill: parent
                                    anchors.leftMargin: 34
                                    anchors.rightMargin: 14
                                    anchors.topMargin: 16
                                    anchors.bottomMargin: 16
                                    radius: 3
                                    color: "transparent"
                                    border.width: 1
                                    border.color: Qt.rgba(232 / 255, 179 / 255, 57 / 255, 0.35)

                                    Column {
                                        anchors.centerIn: parent
                                        width: parent.width - 24
                                        spacing: 10

                                        Rectangle {
                                            anchors.horizontalCenter: parent.horizontalCenter
                                            width: parent.width * 0.78
                                            height: 6
                                            radius: 3
                                            color: "#F4EDE0"
                                        }
                                        Rectangle {
                                            anchors.horizontalCenter: parent.horizontalCenter
                                            width: parent.width * 0.52
                                            height: 4
                                            radius: 2
                                            color: AppTheme.accent
                                            opacity: 0.9
                                        }
                                        Rectangle {
                                            anchors.horizontalCenter: parent.horizontalCenter
                                            width: parent.width * 0.36
                                            height: 2
                                            radius: 1
                                            color: "#F4EDE0"
                                            opacity: 0.35
                                        }
                                    }
                                }
                            }
                        }
                    }

                    // Step 1: Highlighted Literata excerpt + floating dark audio pill.
                    Item {
                        anchors.fill: parent
                        visible: welcome.page === 1

                        Column {
                            x: 44
                            y: 108
                            width: 232
                            spacing: 10

                            Label {
                                width: parent.width
                                text: qsTr("“Don’t follow you,” said Filby.")
                                color: "#6E665A"
                                font.family: "Literata"
                                font.pixelSize: 15
                                lineHeight: 1.5
                                wrapMode: Text.Wrap
                            }

                            Rectangle {
                                width: parent.width
                                height: activeQuote.implicitHeight + 6
                                radius: 4
                                color: AppTheme.accentRead

                                Label {
                                    id: activeQuote
                                    anchors.left: parent.left
                                    anchors.right: parent.right
                                    anchors.verticalCenter: parent.verticalCenter
                                    anchors.leftMargin: 4
                                    anchors.rightMargin: 4
                                    text: qsTr("“Can a cube that does not last for any time at all, have a real existence?”")
                                    color: "#26221D"
                                    font.family: "Literata"
                                    font.pixelSize: 15
                                    lineHeight: 1.5
                                    wrapMode: Text.Wrap
                                }
                            }

                            Label {
                                width: parent.width
                                text: qsTr("Filby became pensive.")
                                color: "#6E665A"
                                font.family: "Literata"
                                font.pixelSize: 15
                                lineHeight: 1.5
                                wrapMode: Text.Wrap
                            }
                        }

                        // Dark floating mini player pill with equalizer bars.
                        Rectangle {
                            x: 48
                            anchors.bottom: parent.bottom
                            anchors.bottomMargin: 92
                            width: 224
                            height: 44
                            radius: 22
                            color: "#1C1B19"

                            Row {
                                anchors.verticalCenter: parent.verticalCenter
                                anchors.left: parent.left
                                anchors.leftMargin: 12
                                spacing: 4

                                Rectangle {
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 26
                                    height: 26
                                    radius: 13
                                    color: AppTheme.accent
                                    Glyph {
                                        anchors.centerIn: parent
                                        width: 12
                                        height: 12
                                        filled: true
                                        path: Icons.playSolid
                                        color: AppTheme.accentOn
                                    }
                                }

                                Item { width: 8; height: 1 }

                                Repeater {
                                    model: [10, 18, 24, 14, 20, 8, 16, 22, 12]
                                    delegate: Rectangle {
                                        id: eqBar
                                        required property int modelData
                                        required property int index
                                        anchors.verticalCenter: parent.verticalCenter
                                        width: 3
                                        height: eqBar.modelData
                                        radius: 1.5
                                        color: eqBar.index < 6 ? "#CFC9BE" : "#6E6A63"
                                    }
                                }
                            }
                        }
                    }

                    // Step 2: Delicate 96 px sparkle + light-theme provenance pills.
                    Column {
                        anchors.centerIn: parent
                        visible: welcome.page === 2
                        spacing: 18

                        Shape {
                            anchors.horizontalCenter: parent.horizontalCenter
                            width: 96
                            height: 96
                            preferredRendererType: Shape.CurveRenderer

                            ShapePath {
                                strokeColor: "#26221D"
                                strokeWidth: 0.9
                                joinStyle: ShapePath.RoundJoin
                                fillColor: AppTheme.accentRead
                                PathSvg { path: "M48 12 L55.2 32.8 L76 40 L55.2 47.2 L48 68 L40.8 47.2 L20 40 L40.8 32.8 Z" }
                            }
                            ShapePath {
                                strokeColor: "#26221D"
                                strokeWidth: 0.9
                                joinStyle: ShapePath.RoundJoin
                                fillColor: "transparent"
                                PathSvg { path: "M76 64 L78.8 71.2 L86 74 L78.8 76.8 L76 84 L73.2 76.8 L66 74 L73.2 71.2 Z" }
                            }
                        }

                        Row {
                            anchors.horizontalCenter: parent.horizontalCenter
                            spacing: 8

                            Rectangle {
                                height: 24
                                width: localPillLbl.implicitWidth + 20
                                radius: 12
                                color: "#E3EFE3"
                                Label {
                                    id: localPillLbl
                                    anchors.centerIn: parent
                                    text: qsTr("On this computer")
                                    color: "#24502C"
                                    font.pixelSize: 11
                                    font.weight: Font.DemiBold
                                }
                            }
                            Rectangle {
                                height: 24
                                width: cloudPillLbl.implicitWidth + 20
                                radius: 12
                                color: "#F4E6CC"
                                Label {
                                    id: cloudPillLbl
                                    anchors.centerIn: parent
                                    text: qsTr("Cloud AI, your key")
                                    color: "#6A4410"
                                    font.pixelSize: 11
                                    font.weight: Font.DemiBold
                                }
                            }
                        }
                    }
                }

                // --- Right copy & footer pane ----------------------------
                Item {
                    Layout.fillWidth: true
                    Layout.fillHeight: true

                    Flickable {
                        anchors.top: parent.top
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: footer.top
                        anchors.topMargin: frame.split ? 40 : 28
                        anchors.leftMargin: frame.split ? 40 : 28
                        anchors.rightMargin: frame.split ? 40 : 28
                        anchors.bottomMargin: 12
                        contentHeight: copyBody.implicitHeight
                        clip: true
                        boundsBehavior: Flickable.StopAtBounds
                        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                        ColumnLayout {
                            id: copyBody
                            width: parent.width
                            spacing: 14

                            Label {
                                Layout.fillWidth: true
                                text: card.current ? card.current.kicker : qsTr("What's new")
                                color: AppTheme.accentInk
                                font.pixelSize: 11
                                font.weight: Font.DemiBold
                                font.capitalization: Font.AllUppercase
                                font.letterSpacing: 0.66
                            }

                            Label {
                                Layout.fillWidth: true
                                text: card.current ? card.current.title : qsTr("What's new in Clothbound %1").arg(AppRuntime.version)
                                color: AppTheme.ink1
                                font.family: "Literata"
                                font.pixelSize: card.current ? 30 : 24
                                font.weight: Font.Medium
                                font.letterSpacing: -0.3
                                lineHeight: 1.15
                                wrapMode: Text.Wrap
                            }

                            Label {
                                Layout.fillWidth: true
                                visible: !!card.current
                                text: card.current ? card.current.lead : ""
                                color: AppTheme.quote
                                font.pixelSize: 14
                                lineHeight: 1.5
                                wrapMode: Text.Wrap
                            }

                            // Welcome points with tactile 28×22 physical keycaps.
                            ColumnLayout {
                                visible: !!card.current
                                Layout.fillWidth: true
                                Layout.topMargin: 4
                                spacing: 10

                                Repeater {
                                    model: card.current ? card.current.points : []
                                    delegate: RowLayout {
                                        id: pointRow
                                        required property var modelData
                                        Layout.fillWidth: true
                                        spacing: 12

                                        KeyHint {
                                            Layout.alignment: Qt.AlignTop
                                            Layout.topMargin: 1
                                            text: pointRow.modelData.key
                                            keycap: true
                                        }
                                        Label {
                                            Layout.fillWidth: true
                                            text: pointRow.modelData.text
                                            color: AppTheme.ink2
                                            font.pixelSize: 13
                                            lineHeight: 1.48
                                            wrapMode: Text.Wrap
                                        }
                                    }
                                }
                            }

                            // Step 0 quick-start alternatives for readers without local files yet.
                            Flow {
                                visible: welcome.mode === "welcome" && welcome.page === 0
                                Layout.fillWidth: true
                                Layout.topMargin: 4
                                spacing: 8

                                TextButton {
                                    size: "compact"
                                    glyph: Icons.globe
                                    text: qsTr("Browse free catalogs")
                                    onClicked: {
                                        welcome.close()
                                        welcome.browseCatalogs()
                                    }
                                }
                                TextButton {
                                    size: "compact"
                                    glyph: Icons.link
                                    text: qsTr("Add from URL")
                                    onClicked: {
                                        welcome.close()
                                        welcome.addFromUrl()
                                    }
                                }
                            }

                            // Post-update "What's new" points keyed by release version.
                            ColumnLayout {
                                visible: !card.current
                                Layout.fillWidth: true
                                Layout.topMargin: 4
                                spacing: 10

                                Repeater {
                                    model: !card.current ? welcome.activeHighlights : []
                                    delegate: RowLayout {
                                        id: newsRow
                                        required property string modelData
                                        Layout.fillWidth: true
                                        spacing: 10
                                        Rectangle {
                                            Layout.alignment: Qt.AlignTop
                                            Layout.topMargin: 7
                                            Layout.preferredWidth: 6
                                            Layout.preferredHeight: 6
                                            radius: 3
                                            color: AppTheme.accent
                                        }
                                        Label {
                                            Layout.fillWidth: true
                                            text: newsRow.modelData
                                            color: AppTheme.ink2
                                            font.pixelSize: 13
                                            lineHeight: 1.45
                                            wrapMode: Text.Wrap
                                        }
                                    }
                                }
                            }
                        }
                    }

                    RowLayout {
                        id: footer
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        anchors.leftMargin: frame.split ? 40 : 28
                        anchors.rightMargin: frame.split ? 40 : 28
                        anchors.bottomMargin: 28
                        spacing: 8

                        // Step dots (18 px active pill, 6 px inactive).
                        Row {
                            visible: welcome.mode === "welcome"
                            spacing: 6
                            Accessible.name: qsTr("Step %1 of %2").arg(welcome.page + 1).arg(welcome.pages.length)
                            Repeater {
                                model: welcome.pages.length
                                delegate: Rectangle {
                                    id: stepDot
                                    required property int index
                                    width: stepDot.index === welcome.page ? 18 : 6
                                    height: 6
                                    radius: 3
                                    color: stepDot.index === welcome.page ? AppTheme.accent : Ui.tint(AppTheme.ink1, 0.22)
                                    Behavior on width {
                                        enabled: !AppTheme.reducedMotion
                                        NumberAnimation { duration: 150 }
                                    }
                                }
                            }
                        }

                        Item { Layout.fillWidth: true }

                        TextButton {
                            visible: welcome.mode === "welcome" && welcome.page < welcome.pages.length - 1
                            ghost: true
                            text: qsTr("Skip")
                            onClicked: welcome.close()
                        }
                        TextButton {
                            visible: !!card.current && card.current.action !== ""
                            text: card.current ? card.current.action : ""
                            onClicked: {
                                if (welcome.page === 0) {
                                    welcome.awaitingFolderPick = true
                                    welcome.addBooks()
                                } else {
                                    welcome.close()
                                    welcome.showIntelligence()
                                }
                            }
                        }
                        TextButton {
                            primary: true
                            text: welcome.mode === "welcome" && welcome.page < welcome.pages.length - 1
                                  ? qsTr("Next") : qsTr("Start reading")
                            onClicked: welcome.next()
                        }
                    }
                }
            }
        }
    }
}
