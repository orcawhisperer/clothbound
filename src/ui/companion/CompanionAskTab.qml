pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ClothboundCore
import "../components"

import "../components/Icons.js" as Icons
import "../components/Ui.js" as Ui

// Virtualized conversation tab ("Ask") with incremental ListModel syncing,
// throttled streaming reply, citations, read-aloud, starter prompts, and the
// Ask composer (scope pill, pending snip attachment, cost transparency).
ColumnLayout {
    id: tabRoot

    property bool notNow: false
    property bool clearConfirmOpen: false
    property string throttledAnswer: ""
    property string throttledRendered: ""
    property int throttledFormat: TextEdit.MarkdownText

    readonly property string speakerIcon: "M4.5 9.5 H8.5 L13.5 5.5 V18.5 L8.5 14.5 H4.5 Z M16.5 9 A4.2 4.2 0 0 1 16.5 15 M19 6.5 A7.5 7.5 0 0 1 19 17.5"
    readonly property bool mirrored: LayoutMirroring.enabled

    signal jumpRequested(int chapter, int offset)
    signal saveAsNote(string quote, string note)
    signal showAiSettingsRequested()
    signal chooseWhereRequested()
    signal toastMessage(string message)
    signal clearConfirmClosed()
    signal closeRequested()

    function focusComposer() {
        Qt.callLater(() => {
            if (tabRoot && tabRoot.visible && question)
                question.forceActiveFocus()
        })
    }

    function setDraft(text) {
        question.text = String(text || "")
        question.cursorPosition = question.text.length
    }

    function pinToBottom() {
        talk.stickToBottom = true
        Qt.callLater(talk.scrollToBottom)
    }

    function placeLabel(chapter) {
        const ch = chapter >= 0 ? chapter : AppReader.chapter
        const title = AppReader.titleOfChapter(ch)
        if (title && title !== "")
            return qsTr("“%1”").arg(title)
        if (AppReader.format === "pdf") {
            const pageLbl = AppReader.pdfPageLabel(ch)
            return qsTr("Page %1").arg(pageLbl && pageLbl !== "" ? pageLbl : (ch + 1))
        }
        return qsTr("Chapter %1").arg(ch + 1)
    }

    function formatCents(dollars) {
        const value = Number(dollars) || 0
        if (value <= 0 || value < 0.01)
            return qsTr("less than 1¢")
        if (value < 1.0)
            return qsTr("%1¢").arg(Math.max(1, Math.round(value * 100)))
        return value.toLocaleCurrencyString(Qt.locale("en_US"), "$")
    }

    function jumpOrOpenCitation(cite) {
        if (!cite)
            return
        const bookId = Number(cite.bookId) || 0
        const chapter = Number(cite.chapter) || 0
        const offset = Number(cite.offset) || 0
        if (bookId > 0 && bookId !== AppReader.bookId)
            AppCompanion.activateCitation(bookId, chapter, offset, String(cite.excerpt || ""))
        else
            tabRoot.jumpRequested(chapter, offset)
    }

    function parseSources(jsonText) {
        if (!jsonText)
            return []
        try {
            const parsed = JSON.parse(jsonText)
            return Array.isArray(parsed) ? parsed : []
        } catch (e) {
            return []
        }
    }

    function sendText(raw) {
        const asked = String(raw || "").trim()
        if (asked === "" || AppCompanion.busy)
            return
        if (!AppAi.hasKey && !AppAi.hasLocal) {
            tabRoot.chooseWhereRequested()
            return
        }
        tabRoot.clearConfirmClosed()
        talk.stickToBottom = true
        AppCompanion.ask(asked)
        Qt.callLater(talk.scrollToBottom)
    }

    function send() {
        const hasText = question.text.trim() !== ""
        if ((!hasText && !AppCompanion.hasPendingSnip) || AppCompanion.busy)
            return
        if (!AppAi.hasKey && !AppAi.hasLocal) {
            tabRoot.chooseWhereRequested()
            return
        }
        const asked = question.text
        question.text = ""
        tabRoot.clearConfirmClosed()
        talk.stickToBottom = true
        AppCompanion.ask(asked)
        Qt.callLater(talk.scrollToBottom)
    }

    function syncConversation() {
        const turns = AppCompanion.conversation || []
        let prefixMatch = talkModel.count <= turns.length
        if (prefixMatch) {
            for (let i = 0; i < talkModel.count; ++i) {
                const existing = talkModel.get(i)
                const next = turns[i]
                const nextSnip = next && next.snipUrl ? String(next.snipUrl) : ""
                if (!next || existing.fromUser !== !!next.fromUser || existing.text !== String(next.text || "")
                    || existing.snipUrl !== nextSnip) {
                    prefixMatch = false
                    break
                }
            }
        }
        if (!prefixMatch)
            talkModel.clear()
        for (let i = talkModel.count; i < turns.length; ++i) {
            const t = turns[i]
            talkModel.append({
                fromUser: !!t.fromUser,
                text: String(t.text || ""),
                snipUrl: String(t.snipUrl || ""),
                local: !!t.local,
                provenance: String(t.provenance || ""),
                sourcesJson: t.sources && t.sources.length > 0 ? JSON.stringify(t.sources) : ""
            })
        }
    }

    readonly property var tryPrompts: {
        void(AppReader.bookId); void(AppReader.chapter); void(AppReader.chapterTitle)
        void(AppCompanion.conversation); void(AppCompanion.people); void(AppCompanion.peopleLoaded)
        void(AppCompanion.readingMode); void(AppCompanion.scope)
        return AppCompanion.suggestions()
    }

    readonly property var askEstimateInfo: {
        void(AppReader.chapter); void(AppReader.pageEnd); void(AppReader.progress)
        void(AppAi.preset); void(AppAi.localUrl); void(AppAi.localTextModel); void(AppAi.hasKey)
        void(AppAi.overrideCount); void(AppAi.cloudProvider); void(AppAi.providerName)
        void(AppCompanion.scope); void(AppCompanion.hasPendingSnip)
        return (question.text !== "" || AppCompanion.hasPendingSnip) ? AppCompanion.askEstimate() : ({})
    }

    spacing: 0

    ListModel {
        id: talkModel
    }

    Connections {
        target: AppCompanion
        function onConversationChanged() {
            tabRoot.syncConversation()
            if (talk.stickToBottom)
                Qt.callLater(talk.scrollToBottom)
        }
        function onBusyChanged() {
            if (!AppCompanion.busy && AppCompanion.feature === "ask" && talk.stickToBottom)
                Qt.callLater(talk.scrollToBottom)
        }
    }

    Component.onCompleted: {
        tabRoot.syncConversation()
        if (talkModel.count > 0 || (AppCompanion.feature === "ask" && AppCompanion.busy))
            Qt.callLater(talk.scrollToBottom)
    }

    component JumpChip: AbstractButton {
        id: jumpChip
        property string tipText: ""
        implicitHeight: 22
        implicitWidth: Math.min(Math.max(120, tabRoot.width - 48), jumpLabel.implicitWidth + 16)
        hoverEnabled: true
        focusPolicy: Qt.TabFocus
        Accessible.role: Accessible.Button
        Accessible.name: jumpChip.text
        ToolTip.visible: jumpChip.hovered && jumpChip.tipText !== ""
        ToolTip.delay: 450
        ToolTip.text: jumpChip.tipText
        HoverHandler { cursorShape: Qt.PointingHandCursor }
        background: Rectangle {
            radius: Ui.radius(10, AppTheme.radius)
            color: jumpChip.pressed ? Ui.tint(AppTheme.accent, 0.34)
                 : jumpChip.hovered ? Ui.tint(AppTheme.accent, 0.28) : AppTheme.accentSoft
            Behavior on color { enabled: !AppTheme.reducedMotion; ColorAnimation { duration: 90 } }
            Rectangle {
                anchors.fill: parent
                anchors.margins: -3
                visible: jumpChip.visualFocus
                radius: Ui.radius(13, AppTheme.radius)
                color: "transparent"
                border.width: 2
                border.color: AppTheme.accent
            }
        }
        contentItem: Label {
            id: jumpLabel
            text: jumpChip.text
            color: AppTheme.accentInk
            font.pixelSize: 11
            font.weight: Font.Medium
            elide: Text.ElideRight
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            leftPadding: 8
            rightPadding: 8
        }
    }

    component SmallAction: AbstractButton {
        id: smallAction
        property bool positive: false
        implicitHeight: 22
        implicitWidth: smallActionLabel.implicitWidth + 12
        hoverEnabled: true
        focusPolicy: Qt.TabFocus
        opacity: smallAction.enabled ? 1 : 0.42
        Accessible.role: Accessible.Button
        Accessible.name: smallAction.text
        HoverHandler { cursorShape: Qt.PointingHandCursor }
        background: Rectangle {
            radius: Ui.radius(5, AppTheme.radius)
            color: smallAction.pressed ? AppTheme.fillPressed
                 : smallAction.hovered ? AppTheme.fillHover : "transparent"
            Rectangle {
                anchors.fill: parent
                anchors.margins: -2
                visible: smallAction.visualFocus
                radius: Ui.radius(7, AppTheme.radius)
                color: "transparent"
                border.width: 2
                border.color: AppTheme.accent
            }
        }
        contentItem: Label {
            id: smallActionLabel
            text: smallAction.text
            color: smallAction.positive ? AppTheme.positiveInk
                 : smallAction.hovered ? AppTheme.ink1 : AppTheme.ink4
            font.pixelSize: 11
            font.weight: Font.Medium
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
    }

    component InlineSpeakButton: AbstractButton {
        id: speakBtn
        property string itemId: ""
        property string responseText: ""
        readonly property bool isThisItem: speakBtn.itemId !== "" && AppNarration.speakingResponseId === speakBtn.itemId
        readonly property bool bufferingThis: speakBtn.isThisItem && AppNarration.responseBuffering
        readonly property bool activeThis: speakBtn.isThisItem && AppNarration.speakingResponse
        readonly property bool stopping: speakBtn.activeThis && !speakBtn.bufferingThis

        implicitHeight: 22
        implicitWidth: speakRow.implicitWidth + 12
        hoverEnabled: true
        focusPolicy: Qt.TabFocus
        Accessible.role: Accessible.Button
        Accessible.name: speakBtn.activeThis ? qsTr("Stop reading response") : qsTr("Listen to response")
        HoverHandler { cursorShape: Qt.PointingHandCursor }
        ToolTip.visible: speakBtn.hovered
        ToolTip.delay: 500
        ToolTip.text: speakBtn.bufferingThis ? qsTr("Preparing voice…")
                    : speakBtn.stopping ? qsTr("Stop reading aloud") : qsTr("Read response aloud")
        onClicked: (speakBtn.activeThis || speakBtn.bufferingThis) ? AppNarration.stopResponse()
                                                                   : AppNarration.speakResponse(speakBtn.responseText, speakBtn.itemId)
        background: Rectangle {
            radius: Ui.radius(5, AppTheme.radius)
            color: speakBtn.activeThis
                 ? (speakBtn.pressed ? Ui.tint(AppTheme.accent, 0.28) : speakBtn.hovered ? Ui.tint(AppTheme.accent, 0.22) : AppTheme.accentSoft)
                 : (speakBtn.pressed ? AppTheme.fillPressed : speakBtn.hovered ? AppTheme.fillHover : "transparent")
            border.width: speakBtn.activeThis ? 1 : 0
            border.color: Ui.tint(AppTheme.accent, 0.42)
            Behavior on color { enabled: !AppTheme.reducedMotion; ColorAnimation { duration: 100 } }
            Rectangle {
                anchors.fill: parent
                anchors.margins: -2
                visible: speakBtn.visualFocus
                radius: Ui.radius(7, AppTheme.radius)
                color: "transparent"
                border.width: 2
                border.color: AppTheme.accent
            }
        }
        contentItem: Item {
            Row {
                id: speakRow
                anchors.centerIn: parent
                spacing: 4
                Glyph {
                    visible: !speakBtn.activeThis && !speakBtn.bufferingThis
                    anchors.verticalCenter: parent.verticalCenter
                    width: 12; height: 12; stroke: 1.85
                    path: tabRoot.speakerIcon
                    color: speakBtn.hovered ? AppTheme.ink1 : AppTheme.ink4
                }
                BusyIndicator {
                    visible: speakBtn.bufferingThis
                    running: speakBtn.bufferingThis
                    anchors.verticalCenter: parent.verticalCenter
                    padding: 0; implicitWidth: 13; implicitHeight: 13
                    palette.highlight: AppTheme.accentInk
                }
                Rectangle {
                    visible: speakBtn.stopping
                    anchors.verticalCenter: parent.verticalCenter
                    width: 8; height: 8; radius: 2
                    color: AppTheme.accentInk
                }
                Label {
                    anchors.verticalCenter: parent.verticalCenter
                    text: speakBtn.activeThis ? qsTr("Stop") : qsTr("Listen")
                    color: speakBtn.activeThis ? AppTheme.accentInk : (speakBtn.hovered ? AppTheme.ink1 : AppTheme.ink4)
                    font.pixelSize: 11
                    font.weight: speakBtn.activeThis ? Font.DemiBold : Font.Medium
                }
            }
        }
    }

    component ProvenanceRow: RowLayout {
        id: prov
        property string text: ""
        property bool local: false
        Layout.fillWidth: true
        visible: prov.text !== ""
        spacing: 6
        Glyph {
            Layout.preferredWidth: 12; Layout.preferredHeight: 12; stroke: 2.0
            path: prov.local ? Icons.computer : Icons.cloud
            color: AppTheme.ink4
        }
        Label {
            Layout.fillWidth: true
            text: prov.text
            color: AppTheme.ink4
            font.pixelSize: 11
            wrapMode: Text.Wrap
        }
    }

    // Quiet inline confirmation before clearing a multi-turn thread.
    Rectangle {
        visible: tabRoot.clearConfirmOpen && AppCompanion.conversation.length > 0
        Layout.fillWidth: true
        Layout.leftMargin: 16
        Layout.rightMargin: 16
        Layout.topMargin: 10
        implicitHeight: clearRow.implicitHeight + 16
        radius: Ui.radius(9, AppTheme.radius)
        color: Ui.tint(AppTheme.ink1, 0.05)
        border.width: 1
        border.color: AppTheme.hairline
        RowLayout {
            id: clearRow
            anchors.fill: parent
            anchors.leftMargin: 10; anchors.rightMargin: 8; anchors.topMargin: 8; anchors.bottomMargin: 8
            spacing: 6
            Label {
                Layout.fillWidth: true
                text: qsTr("Start a new thread?")
                color: AppTheme.ink2
                font.pixelSize: 12
                font.weight: Font.Medium
                elide: Text.ElideRight
            }
            TextButton {
                size: "compact"; ghost: true
                text: qsTr("Cancel")
                Accessible.role: Accessible.Button
                onClicked: tabRoot.clearConfirmClosed()
            }
            TextButton {
                size: "compact"; primary: true
                text: qsTr("Clear")
                Accessible.role: Accessible.Button
                onClicked: {
                    tabRoot.clearConfirmClosed()
                    AppCompanion.newConversation()
                    tabRoot.focusComposer()
                }
            }
        }
    }

    Item {
        id: listContainer
        Layout.fillWidth: true
        Layout.fillHeight: true

        ListView {
            id: talk
            property bool stickToBottom: true
            property bool autoScrolling: false
            property real lastContentY: 0

            function scrollToBottom() {
                talk.autoScrolling = true
                const minY = talk.originY - talk.topMargin
                const targetY = Math.max(minY, talk.originY + talk.contentHeight + talk.bottomMargin - talk.height)
                talk.contentY = targetY
                talk.lastContentY = targetY
                talk.autoScrolling = false
            }

            anchors.fill: parent
            clip: true
            topMargin: 18
            bottomMargin: 18
            spacing: 16
            cacheBuffer: 600
            model: talkModel
            boundsBehavior: Flickable.StopAtBounds
            maximumFlickVelocity: 4500
            flickDeceleration: 2200
            pixelAligned: true
            Accessible.role: Accessible.List
            Accessible.name: qsTr("Conversation")
            ScrollBar.vertical: ScrollBar {}
            SmoothWheel { stepSize: 115 }

            onContentYChanged: {
                if (!talk.autoScrolling) {
                    const maxY = Math.max(talk.originY - talk.topMargin, talk.originY + talk.contentHeight + talk.bottomMargin - talk.height)
                    const nearBottom = (talk.contentY >= maxY - 28)
                    if (nearBottom)
                        talk.stickToBottom = true
                    else if (talk.contentY < talk.lastContentY - 2)
                        talk.stickToBottom = false
                }
                talk.lastContentY = talk.contentY
            }
            onContentHeightChanged: {
                if (talk.stickToBottom && (talkModel.count > 0 || (AppCompanion.feature === "ask" && AppCompanion.busy)))
                    Qt.callLater(talk.scrollToBottom)
            }

            header: Item {
                id: talkHeader
                width: talk.width
                visible: talkModel.count === 0
                implicitHeight: talkHeader.visible ? headerCol.implicitHeight : 0
                height: talkHeader.implicitHeight

                ColumnLayout {
                    id: headerCol
                    x: 16
                    width: talkHeader.width - 32
                    spacing: 16

                    Rectangle {
                        Layout.fillWidth: true
                        visible: tabRoot.notNow && !AppAi.hasKey && !AppAi.hasLocal && talkModel.count === 0
                        implicitHeight: setupCol.implicitHeight + 24
                        radius: Ui.radius(10, AppTheme.radius)
                        color: Ui.tint(AppTheme.ink1, 0.04)
                        border.width: 1
                        border.color: AppTheme.hairline
                        ColumnLayout {
                            id: setupCol
                            anchors.fill: parent
                            anchors.margins: 12
                            spacing: 8
                            Label {
                                Layout.fillWidth: true
                                text: qsTr("Companion isn't set up yet")
                                color: AppTheme.ink1
                                font.pixelSize: 13
                                font.weight: Font.DemiBold
                            }
                            Label {
                                Layout.fillWidth: true
                                text: qsTr("Choose a model on this computer or connect a cloud AI provider with your key to ask about the book.")
                                color: AppTheme.ink3
                                font.pixelSize: 12
                                wrapMode: Text.Wrap
                                lineHeight: 1.45
                            }
                            RowLayout {
                                spacing: 8
                                TextButton {
                                    size: "compact"; primary: true
                                    text: qsTr("Choose where it runs")
                                    Accessible.role: Accessible.Button
                                    onClicked: tabRoot.chooseWhereRequested()
                                }
                                TextButton {
                                    size: "compact"; ghost: true
                                    text: qsTr("Settings")
                                    Accessible.role: Accessible.Button
                                    onClicked: tabRoot.showAiSettingsRequested()
                                }
                            }
                        }
                    }

                    Label {
                        Layout.fillWidth: true
                        visible: !(tabRoot.notNow && !AppAi.hasKey && !AppAi.hasLocal)
                                 && talkModel.count === 0 && !(AppCompanion.feature === "ask" && AppCompanion.busy)
                        text: AppCompanion.scope === "shelf"
                              ? qsTr("Synthesize ideas, compare methods, and trace citations across documents on this shelf.")
                              : AppCompanion.scope === "book"
                              ? (AppCompanion.studyMode
                                 ? qsTr("Ask about equations, proofs, methods, or findings anywhere in this document — or snip any figure or formula.")
                                 : qsTr("Ask anything across the entire book, including later chapters and appendices."))
                              : qsTr("Ask anything about the book so far: who someone is, why something happened, or what a phrase means. Nothing past your page is read.")
                        color: AppTheme.ink3
                        font.pixelSize: 13
                        wrapMode: Text.Wrap
                        lineHeight: 1.5
                    }
                }
            }

            delegate: Item {
                id: turnWrap
                required property int index
                required property bool fromUser
                required property string text
                required property string snipUrl
                required property bool local
                required property string provenance
                required property string sourcesJson
                width: talk.width
                implicitHeight: turnBox.implicitHeight
                height: turnWrap.implicitHeight

                ColumnLayout {
                    id: turnBox
                    x: 16
                    width: turnWrap.width - 32
                    property bool copied: false
                    readonly property bool hasUserSnip: turnWrap.fromUser && turnWrap.snipUrl !== ""
                    readonly property var turnSources: tabRoot.parseSources(turnWrap.sourcesJson)
                    readonly property bool turnHasMath: !turnWrap.fromUser && turnWrap.text !== "" && AppCompanion.hasMath(turnWrap.text)
                    spacing: 10

                    Timer {
                        id: copyReset
                        interval: 1500
                        onTriggered: turnBox.copied = false
                    }

                    Item {
                        id: bubbleHolder
                        Layout.fillWidth: true
                        implicitHeight: bubbleRect.implicitHeight

                        TextMetrics {
                            id: userMetrics
                            font: said.font
                            text: turnWrap.fromUser ? turnWrap.text : ""
                        }

                        Rectangle {
                            id: bubbleRect
                            readonly property real maxBubbleW: Math.min(Math.max(280, bubbleHolder.width * 0.78), bubbleHolder.width * 0.88)
                            width: turnWrap.fromUser
                                   ? (turnBox.hasUserSnip
                                      ? bubbleRect.maxBubbleW
                                      : Math.min(bubbleRect.maxBubbleW, Math.max(48, Math.ceil(userMetrics.advanceWidth) + 26)))
                                   : bubbleHolder.width
                            x: turnWrap.fromUser
                               ? (tabRoot.mirrored ? 0 : Math.max(0, bubbleHolder.width - bubbleRect.width))
                               : 0
                            implicitHeight: bubbleContent.implicitHeight + (turnWrap.fromUser ? 18 : 0)
                            height: bubbleRect.implicitHeight
                            radius: Ui.radius(12, AppTheme.radius)
                            color: turnWrap.fromUser ? Ui.tint(AppTheme.ink1, 0.08) : "transparent"

                            Column {
                                id: bubbleContent
                                x: turnWrap.fromUser ? 12 : 0
                                y: turnWrap.fromUser ? 9 : 0
                                width: bubbleRect.width - (turnWrap.fromUser ? 24 : 0)
                                spacing: 8

                                Rectangle {
                                    id: snipBox
                                    visible: turnBox.hasUserSnip
                                    width: bubbleContent.width
                                    height: snipBox.visible
                                            ? (snipThumb.implicitWidth > 0 && snipThumb.implicitHeight > 0
                                               ? Math.min(136, Math.max(56, Math.round((snipBox.width - 8) * snipThumb.implicitHeight / snipThumb.implicitWidth) + 8))
                                               : 84)
                                            : 0
                                    radius: Ui.radius(8, AppTheme.radius)
                                    color: AppTheme.drawer
                                    border.width: 1
                                    border.color: AppTheme.hairline
                                    clip: true

                                    Image {
                                        id: snipThumb
                                        anchors.fill: parent
                                        anchors.margins: 4
                                        source: turnBox.hasUserSnip ? turnWrap.snipUrl : ""
                                        fillMode: Image.PreserveAspectFit
                                        asynchronous: true
                                        sourceSize.width: 512
                                        sourceSize.height: 272
                                        mipmap: true
                                        smooth: true
                                    }
                                }

                                TextEdit {
                                    id: said
                                    width: bubbleContent.width
                                    text: turnWrap.fromUser
                                          ? turnWrap.text
                                          : (turnWrap.text === "" ? ""
                                             : (turnBox.turnHasMath
                                                ? AppCompanion.formatDisplayHtml(turnWrap.text, AppTheme.fill)
                                                : AppCompanion.sanitizeMarkdown(turnWrap.text)))
                                    readOnly: true
                                    selectByMouse: true
                                    wrapMode: Text.Wrap
                                    textFormat: turnWrap.fromUser
                                                ? TextEdit.PlainText
                                                : (turnBox.turnHasMath ? TextEdit.RichText : TextEdit.MarkdownText)
                                    color: turnWrap.fromUser ? AppTheme.ink1 : AppTheme.ink2
                                    selectionColor: AppTheme.accentSoft
                                    font.pixelSize: 13
                                }
                            }
                        }
                    }

                    Flow {
                        Layout.fillWidth: true
                        visible: !turnWrap.fromUser && turnBox.turnSources.length > 0
                        spacing: 6
                        Repeater {
                            model: !turnWrap.fromUser ? turnBox.turnSources : []
                            delegate: JumpChip {
                                id: sourceChip
                                required property var modelData
                                text: String(sourceChip.modelData.label || tabRoot.placeLabel(Number(sourceChip.modelData.chapter) || 0))
                                tipText: sourceChip.modelData.bookTitle
                                         ? (String(sourceChip.modelData.bookTitle) + (sourceChip.modelData.excerpt ? " — " + String(sourceChip.modelData.excerpt) : ""))
                                         : String(sourceChip.modelData.excerpt || "")
                                onClicked: tabRoot.jumpOrOpenCitation(sourceChip.modelData)
                            }
                        }
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        visible: !turnWrap.fromUser && turnWrap.text !== ""
                        spacing: 4

                        ProvenanceRow {
                            local: turnWrap.local
                            text: turnWrap.provenance
                        }

                        RowLayout {
                            spacing: 4
                            SmallAction {
                                positive: turnBox.copied
                                text: turnBox.copied ? qsTr("Copied ✓") : qsTr("Copy")
                                onClicked: {
                                    AppReader.copyText(turnWrap.text)
                                    turnBox.copied = true
                                    copyReset.restart()
                                    tabRoot.toastMessage(qsTr("Copied"))
                                }
                            }
                            InlineSpeakButton {
                                itemId: "ask-" + turnWrap.index
                                responseText: turnWrap.text
                            }
                            SmallAction {
                                text: qsTr("Save as note")
                                onClicked: {
                                    const prev = turnWrap.index > 0 ? talkModel.get(turnWrap.index - 1) : null
                                    const quote = prev && prev.fromUser ? String(prev.text || "") : tabRoot.placeLabel(AppReader.chapter)
                                    tabRoot.saveAsNote(quote, turnWrap.text)
                                }
                            }
                        }
                    }
                }
            }

            footer: Item {
                id: talkFooter
                width: talk.width
                readonly property real topGap: talkModel.count > 0 ? 16 : 0
                readonly property real minEmptyH: talkModel.count === 0
                    ? Math.max(0, talk.height - 36 - (talk.headerItem ? talk.headerItem.height : 0))
                    : 0
                implicitHeight: Math.max(footerCol.implicitHeight + talkFooter.topGap, talkFooter.minEmptyH)
                height: talkFooter.implicitHeight

                ColumnLayout {
                    id: footerCol
                    x: 16
                    y: talkFooter.topGap
                    width: talkFooter.width - 32
                    height: talkFooter.height - talkFooter.topGap
                    spacing: 16

                    ColumnLayout {
                        Layout.fillWidth: true
                        visible: AppCompanion.feature === "ask" && AppCompanion.busy && tabRoot.throttledAnswer === ""
                        spacing: 8
                        Skeleton { Layout.fillWidth: true; Layout.preferredHeight: 12 }
                        Skeleton { Layout.fillWidth: true; Layout.rightMargin: 22; Layout.preferredHeight: 12 }
                        Skeleton { Layout.fillWidth: true; Layout.rightMargin: 48; Layout.preferredHeight: 12 }
                    }

                    TextEdit {
                        Layout.fillWidth: true
                        visible: AppCompanion.feature === "ask" && AppCompanion.busy && tabRoot.throttledAnswer !== ""
                        readOnly: true
                        selectByMouse: true
                        wrapMode: Text.Wrap
                        textFormat: tabRoot.throttledFormat
                        text: tabRoot.throttledRendered
                        color: AppTheme.ink2
                        selectionColor: AppTheme.accentSoft
                        font.pixelSize: 13
                    }

                    Flow {
                        Layout.fillWidth: true
                        visible: AppCompanion.feature === "ask" && AppCompanion.busy && AppCompanion.currentSources.length > 0
                        spacing: 6
                        Repeater {
                            model: AppCompanion.currentSources
                            delegate: JumpChip {
                                id: liveSourceChip
                                required property var modelData
                                text: String(liveSourceChip.modelData.label || tabRoot.placeLabel(Number(liveSourceChip.modelData.chapter) || 0))
                                tipText: liveSourceChip.modelData.bookTitle
                                         ? (String(liveSourceChip.modelData.bookTitle) + (liveSourceChip.modelData.excerpt ? " — " + String(liveSourceChip.modelData.excerpt) : ""))
                                         : String(liveSourceChip.modelData.excerpt || "")
                                onClicked: tabRoot.jumpOrOpenCitation(liveSourceChip.modelData)
                            }
                        }
                    }

                    RowLayout {
                        id: workingRow
                        Layout.fillWidth: true
                        visible: AppCompanion.feature === "ask" && AppCompanion.busy
                        spacing: 8
                        BusyIndicator { running: workingRow.visible; implicitWidth: 18; implicitHeight: 18 }
                        Label {
                            Layout.fillWidth: true
                            text: AppCompanion.status
                            color: AppTheme.ink3
                            font.pixelSize: 12
                            elide: Text.ElideRight
                        }
                        TextButton {
                            size: "compact"
                            text: qsTr("Stop")
                            Accessible.role: Accessible.Button
                            onClicked: AppCompanion.stop()
                        }
                    }

                    Rectangle {
                        id: askErrCard
                        readonly property string message: AppCompanion.feature === "ask" ? AppCompanion.problem : ""
                        Layout.fillWidth: true
                        visible: askErrCard.message !== ""
                        implicitHeight: askErrCol.implicitHeight + 20
                        radius: Ui.radius(10, AppTheme.radius)
                        color: Ui.tint(AppTheme.danger, 0.08)
                        border.width: 1
                        border.color: Ui.tint(AppTheme.danger, 0.24)
                        ColumnLayout {
                            id: askErrCol
                            anchors.fill: parent
                            anchors.margins: 10
                            spacing: 8
                            Label {
                                Layout.fillWidth: true
                                text: askErrCard.message
                                color: AppTheme.danger
                                font.pixelSize: 12
                                wrapMode: Text.Wrap
                                lineHeight: 1.4
                            }
                            Flow {
                                Layout.fillWidth: true
                                visible: AppCompanion.canRetry || AppCompanion.problemIsConfig
                                spacing: 6
                                TextButton {
                                    visible: AppCompanion.canRetry
                                    size: "compact"
                                    text: qsTr("Try again")
                                    Accessible.role: Accessible.Button
                                    onClicked: AppCompanion.retry()
                                }
                                TextButton {
                                    visible: AppCompanion.problemIsConfig
                                    size: "compact"
                                    primary: !AppCompanion.canRetry
                                    text: qsTr("Intelligence settings")
                                    Accessible.role: Accessible.Button
                                    onClicked: tabRoot.showAiSettingsRequested()
                                }
                                TextButton {
                                    size: "compact"
                                    ghost: true
                                    text: qsTr("Dismiss")
                                    Accessible.role: Accessible.Button
                                    onClicked: AppCompanion.clearProblem()
                                }
                            }
                        }
                    }

                    Item {
                        Layout.fillHeight: true
                        visible: talkModel.count === 0
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        visible: !AppCompanion.busy && (AppAi.hasKey || AppAi.hasLocal) && tabRoot.tryPrompts.length > 0
                        spacing: 6
                        Label {
                            text: qsTr("Try")
                            color: AppTheme.ink4
                            font.pixelSize: 11
                            font.weight: Font.DemiBold
                        }
                        Repeater {
                            model: tabRoot.tryPrompts
                            delegate: AbstractButton {
                                id: tryBtn
                                required property string modelData
                                Layout.fillWidth: true
                                implicitHeight: tryLabel.implicitHeight + 16
                                hoverEnabled: true
                                focusPolicy: Qt.TabFocus
                                Accessible.role: Accessible.Button
                                Accessible.name: tryBtn.modelData
                                onClicked: tabRoot.sendText(tryBtn.modelData)
                                HoverHandler { cursorShape: Qt.PointingHandCursor }
                                background: Rectangle {
                                    radius: Ui.radius(7, AppTheme.radius)
                                    color: tryBtn.pressed ? AppTheme.fillPressed
                                         : tryBtn.hovered ? AppTheme.fill : "transparent"
                                    border.width: 1
                                    border.color: AppTheme.hairline
                                    Behavior on color { enabled: !AppTheme.reducedMotion; ColorAnimation { duration: 90 } }
                                    Rectangle {
                                        anchors.fill: parent
                                        anchors.margins: -3
                                        visible: tryBtn.visualFocus
                                        radius: Ui.radius(10, AppTheme.radius)
                                        color: "transparent"
                                        border.width: 2
                                        border.color: AppTheme.accent
                                    }
                                }
                                contentItem: Label {
                                    id: tryLabel
                                    text: tryBtn.modelData
                                    color: tryBtn.hovered ? AppTheme.ink1 : AppTheme.ink2
                                    font.pixelSize: 13
                                    wrapMode: Text.Wrap
                                    leftPadding: 10; rightPadding: 10; topPadding: 8; bottomPadding: 8
                                }
                            }
                        }
                    }
                }
            }
        }

        // Floating "Jump to latest" pill when reader scrolls up during a thread or stream.
        AbstractButton {
            id: jumpLatestBtn
            anchors.right: listContainer.right
            anchors.rightMargin: 16
            anchors.bottom: listContainer.bottom
            anchors.bottomMargin: 12
            readonly property bool wanted: !talk.stickToBottom && (talk.contentHeight + talk.topMargin + talk.bottomMargin) > talk.height + 40
                                           && (talkModel.count > 0 || (AppCompanion.feature === "ask" && AppCompanion.busy))
            opacity: jumpLatestBtn.wanted ? 1 : 0
            visible: jumpLatestBtn.opacity > 0.01
            Behavior on opacity { enabled: !AppTheme.reducedMotion; NumberAnimation { duration: 140 } }
            implicitHeight: 28
            implicitWidth: jumpLatestRow.implicitWidth + 18
            hoverEnabled: true
            focusPolicy: Qt.TabFocus
            Accessible.role: Accessible.Button
            Accessible.name: qsTr("Jump to latest message")
            onClicked: tabRoot.pinToBottom()
            HoverHandler { cursorShape: Qt.PointingHandCursor }
            background: Rectangle {
                radius: Ui.radius(14, AppTheme.radius)
                color: jumpLatestBtn.hovered ? AppTheme.raised : AppTheme.overlay
                border.width: 1
                border.color: AppTheme.separator
            }
            contentItem: Row {
                id: jumpLatestRow
                anchors.centerIn: parent
                spacing: 5
                Glyph {
                    anchors.verticalCenter: parent.verticalCenter
                    width: 11; height: 11; stroke: 2.2
                    path: Icons.chevronDown
                    color: AppTheme.ink1
                }
                Label {
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("Latest")
                    color: AppTheme.ink1
                    font.pixelSize: 11
                    font.weight: Font.Medium
                }
            }
        }
    }

    // --- Ask composer (scope pill, pending snip, cost preview, input) ------
    Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: AppTheme.hairline }
    ColumnLayout {
        Layout.fillWidth: true
        Layout.leftMargin: 16
        Layout.rightMargin: 16
        Layout.topMargin: 10
        Layout.bottomMargin: 14
        spacing: 7

        Segmented {
            Layout.fillWidth: true
            Layout.preferredHeight: 26
            compact: true
            Accessible.name: qsTr("Answer scope")
            model: [
                { value: "upto", label: qsTr("Up to here") },
                { value: "book", label: qsTr("Whole book") },
                { value: "shelf", label: qsTr("This shelf") }
            ]
            current: AppCompanion.scope
            onActivated: (value) => AppCompanion.scope = String(value)
        }

        Rectangle {
            visible: AppCompanion.hasPendingSnip
            Layout.fillWidth: true
            implicitHeight: pendingSnipRow.implicitHeight + 12
            radius: Ui.radius(9, AppTheme.radius)
            color: Ui.tint(AppTheme.ink1, 0.04)
            border.width: 1
            border.color: AppTheme.hairline
            RowLayout {
                id: pendingSnipRow
                anchors.fill: parent
                anchors.leftMargin: 8; anchors.rightMargin: 6; anchors.topMargin: 6; anchors.bottomMargin: 6
                spacing: 8
                Rectangle {
                    Layout.preferredWidth: 44
                    Layout.preferredHeight: 32
                    radius: Ui.radius(5, AppTheme.radius)
                    color: AppTheme.drawer
                    border.width: 1
                    border.color: AppTheme.hairline
                    clip: true
                    Image {
                        anchors.fill: parent
                        anchors.margins: 2
                        source: AppCompanion.pendingSnipUrl
                        fillMode: Image.PreserveAspectFit
                        asynchronous: true
                        sourceSize.width: 96
                        sourceSize.height: 72
                        mipmap: true
                        smooth: true
                    }
                }
                Label {
                    Layout.fillWidth: true
                    text: AppCompanion.pendingSnipPage >= 0
                          ? qsTr("Snipped region · %1").arg(tabRoot.placeLabel(AppCompanion.pendingSnipPage))
                          : qsTr("Snipped region attached")
                    color: AppTheme.ink2
                    font.pixelSize: 12
                    font.weight: Font.Medium
                    elide: Text.ElideRight
                }
                IconButton {
                    implicitWidth: 24; implicitHeight: 24
                    glyph: Icons.close
                    tone: AppTheme.ink3
                    tip: qsTr("Remove snipped image")
                    Accessible.role: Accessible.Button
                    onClicked: AppCompanion.clearPendingSnip()
                }
            }
        }

        ProvenanceRow {
            visible: (question.text.trim() !== "" || AppCompanion.hasPendingSnip) && Boolean(tabRoot.askEstimateInfo.where) && (AppAi.hasKey || AppAi.hasLocal)
            local: Boolean(tabRoot.askEstimateInfo.local)
            text: !tabRoot.askEstimateInfo.where ? ""
                : tabRoot.askEstimateInfo.local
                  ? (AppCompanion.scope === "shelf" ? qsTr("%1 · passages across this shelf").arg(String(tabRoot.askEstimateInfo.where))
                     : AppCompanion.scope === "book" ? qsTr("%1 · passages across the whole book").arg(String(tabRoot.askEstimateInfo.where))
                     : qsTr("%1 · passages found in the book so far").arg(String(tabRoot.askEstimateInfo.where)))
                  : (AppCompanion.scope === "shelf"
                     ? qsTr("%1 · matching passages across this shelf · %2").arg(String(tabRoot.askEstimateInfo.where)).arg(tabRoot.formatCents(tabRoot.askEstimateInfo.cost))
                     : qsTr("%1 · about %Ln words · %2", "", Number(tabRoot.askEstimateInfo.words) || 0)
                           .arg(String(tabRoot.askEstimateInfo.where)).arg(tabRoot.formatCents(tabRoot.askEstimateInfo.cost)))
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(140, Math.max(40, question.implicitHeight + 20))
            radius: Ui.radius(12, AppTheme.radius)
            color: Ui.tint(AppTheme.ink1, 0.06)
            border.width: 1
            border.color: question.activeFocus ? AppTheme.accent : AppTheme.hairline
            Behavior on border.color { enabled: !AppTheme.reducedMotion; ColorAnimation { duration: 100 } }

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 12
                anchors.rightMargin: 6
                spacing: 8

                Flickable {
                    id: questionScroll
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.topMargin: 10
                    Layout.bottomMargin: 10
                    clip: true
                    contentWidth: questionScroll.width
                    contentHeight: question.implicitHeight
                    boundsBehavior: Flickable.StopAtBounds

                    TextEdit {
                        id: question
                        width: questionScroll.width
                        wrapMode: Text.Wrap
                        color: AppTheme.ink1
                        selectionColor: AppTheme.accentSoft
                        font.pixelSize: 13
                        selectByMouse: true
                        Accessible.role: Accessible.EditableText
                        Accessible.name: questionPlaceholder.text
                        onCursorRectangleChanged: {
                            if (question.cursorRectangle.y < questionScroll.contentY)
                                questionScroll.contentY = question.cursorRectangle.y
                            else if (question.cursorRectangle.y + question.cursorRectangle.height > questionScroll.contentY + questionScroll.height)
                                questionScroll.contentY = question.cursorRectangle.y + question.cursorRectangle.height - questionScroll.height
                        }
                        Keys.onReturnPressed: (event) => {
                            if (event.modifiers & Qt.ShiftModifier)
                                event.accepted = false
                            else
                                tabRoot.send()
                        }
                        Keys.onEnterPressed: (event) => {
                            if (event.modifiers & Qt.ShiftModifier)
                                event.accepted = false
                            else
                                tabRoot.send()
                        }
                        Keys.onEscapePressed: (event) => {
                            if (tabRoot.clearConfirmOpen)
                                tabRoot.clearConfirmClosed()
                            else
                                tabRoot.closeRequested()
                        }

                        Text {
                            id: questionPlaceholder
                            anchors.fill: parent
                            visible: question.text === ""
                            textFormat: Text.PlainText
                            text: (!AppAi.hasKey && !AppAi.hasLocal) ? qsTr("Set up a model to ask about the book…")
                                : AppCompanion.hasPendingSnip ? qsTr("Ask about this snipped region…")
                                : AppCompanion.scope === "shelf"
                                  ? (AppCompanion.shelfLabel !== "" ? qsTr("Ask across %1…").arg(AppCompanion.shelfLabel) : qsTr("Ask across this shelf…"))
                                : AppCompanion.scope === "book"
                                  ? (AppCompanion.studyMode ? qsTr("Ask about this document…") : qsTr("Ask about the whole book…"))
                                : qsTr("Ask about the book so far…")
                            color: AppTheme.ink4
                            font: question.font
                            elide: Text.ElideRight
                        }
                    }
                }

                AbstractButton {
                    id: sendBtn
                    readonly property bool stopping: AppCompanion.busy && AppCompanion.feature === "ask"
                    Layout.alignment: Qt.AlignBottom
                    Layout.bottomMargin: 6
                    implicitWidth: 28; implicitHeight: 28
                    hoverEnabled: true
                    focusPolicy: Qt.TabFocus
                    enabled: sendBtn.stopping || ((question.text.trim() !== "" || AppCompanion.hasPendingSnip) && !AppCompanion.busy)
                    opacity: sendBtn.enabled ? 1 : 0.35
                    Accessible.role: Accessible.Button
                    Accessible.name: sendBtn.stopping ? qsTr("Stop") : qsTr("Ask")
                    onClicked: sendBtn.stopping ? AppCompanion.stop() : tabRoot.send()
                    HoverHandler { enabled: sendBtn.enabled; cursorShape: Qt.PointingHandCursor }
                    ToolTip.visible: sendBtn.hovered
                    ToolTip.delay: 500
                    ToolTip.text: sendBtn.stopping ? qsTr("Stop generating") : qsTr("Ask (Enter)")
                    background: Rectangle {
                        radius: Ui.radius(7, AppTheme.radius)
                        color: sendBtn.stopping
                             ? (sendBtn.pressed ? Ui.tint(AppTheme.ink1, 0.24) : sendBtn.hovered ? Ui.tint(AppTheme.ink1, 0.18) : Ui.tint(AppTheme.ink1, 0.13))
                             : (sendBtn.enabled && sendBtn.pressed ? Qt.darker(AppTheme.accent, 1.12)
                                : sendBtn.enabled && sendBtn.hovered ? Qt.lighter(AppTheme.accent, 1.06) : AppTheme.accent)
                        Behavior on color { enabled: !AppTheme.reducedMotion; ColorAnimation { duration: 100 } }
                        Rectangle {
                            anchors.fill: parent
                            anchors.margins: -3
                            visible: sendBtn.visualFocus
                            radius: Ui.radius(10, AppTheme.radius)
                            color: "transparent"
                            border.width: 2
                            border.color: AppTheme.accent
                        }
                    }
                    contentItem: Item {
                        Glyph {
                            visible: !sendBtn.stopping
                            anchors.centerIn: parent
                            width: 14; height: 14; stroke: 2.4
                            path: Icons.arrowUp
                            color: AppTheme.accentOn
                        }
                        Rectangle {
                            visible: sendBtn.stopping
                            anchors.centerIn: parent
                            width: 10; height: 10; radius: 2
                            color: AppTheme.ink1
                        }
                    }
                }
            }
        }
    }
}
