pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ClothboundCore
import "../components"

import "../components/Icons.js" as Icons
import "../components/Ui.js" as Ui

// Finding words in the book: type, and every place they're found is listed
// by chapter; Enter goes to the next. Once you're reading at one, the list
// folds away and n and N go on stepping through them.
FocusScope {
    id: bar

    property bool open: false
    // The list is showing (while typing or choosing); folded otherwise.
    property bool expanded: false
    property bool pendingJump: false
    property bool pendingBackwards: false
    property var look

    signal jumped(var hit)
    signal closed()

    readonly property bool editing: open && expanded

    Accessible.role: Accessible.Dialog
    Accessible.name: qsTr("Search in book")

    function show() {
        bar.open = true
        bar.expanded = true
        bar.pendingJump = false
        input.forceActiveFocus()
        input.selectAll()
    }
    function close() {
        if (!bar.open)
            return
        bar.open = false
        bar.expanded = false
        bar.pendingJump = false
        typing.stop()
        AppBookSearch.clear()
        bar.closed()
    }
    function fold() {
        bar.expanded = false
        input.focus = false
    }
    function jump(index) {
        if (AppBookSearch.count === 0)
            return
        AppBookSearch.current = index
        const hit = AppBookSearch.results[AppBookSearch.current]
        if (hit)
            bar.jumped(hit)
    }
    function submit(backwards) {
        typing.stop()
        const wanted = input.text.trim()
        if (wanted === "")
            return
        // If results for this exact query are already ready, step right to them;
        // otherwise start the search and wait (never folding before async results arrive).
        if (wanted === AppBookSearch.query && !AppBookSearch.searching && AppBookSearch.count > 0) {
            if (backwards)
                bar.previous()
            else
                bar.next()
            bar.fold()
            return
        }
        bar.pendingBackwards = !!backwards
        bar.pendingJump = !AppBookSearch.byMeaning
        bar.expanded = true
        AppBookSearch.find(input.text)
    }
    function next() { bar.jump(AppBookSearch.current + 1) }
    function previous() { bar.jump(AppBookSearch.current < 0 ? AppBookSearch.count - 1 : AppBookSearch.current - 1) }

    Connections {
        target: AppBookSearch
        function onChanged() {
            if (bar.pendingJump && !AppBookSearch.searching) {
                bar.pendingJump = false
                if (AppBookSearch.count > 0) {
                    if (bar.pendingBackwards)
                        bar.previous()
                    else
                        bar.next()
                    bar.fold()
                }
            }
        }
    }

    function escaped(text) {
        return String(text || "").replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;")
    }

    visible: bar.open
    width: Math.min((parent ? parent.width : 720) - 48, 660)
    height: card.height

    Timer {
        id: typing
        interval: 220
        onTriggered: if (!AppBookSearch.byMeaning) AppBookSearch.find(input.text)
    }

    // Soft elevation shadow.
    Rectangle {
        z: -2
        anchors.fill: card
        anchors.leftMargin: -4
        anchors.rightMargin: -4
        anchors.topMargin: 8
        anchors.bottomMargin: -14
        radius: card.radius > 0 ? card.radius + 4 : 0
        color: "black"
        opacity: (bar.look && bar.look.dark) ? 0.34 : 0.11
    }
    Rectangle {
        z: -1
        anchors.fill: card
        anchors.topMargin: 3
        anchors.bottomMargin: -5
        radius: card.radius
        color: "black"
        opacity: (bar.look && bar.look.dark) ? 0.28 : 0.08
    }

    Rectangle {
        id: card
        width: parent.width
        height: searchHeader.height + (bar.expanded && list.count > 0 ? list.height + 10 : 0)
                + (bar.expanded && note.visible ? note.height + 8 : 0)
        radius: Ui.radius(12, AppTheme.radius)
        color: bar.look ? bar.look.popover : AppTheme.overlay
        border.width: 1
        border.color: bar.look ? bar.look.line : AppTheme.separator
        clip: true

        // Keep clicks and wheel inside the card from dismissing it via the scrim.
        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.AllButtons
            onWheel: (wheel) => { wheel.accepted = true }
        }

        RowLayout {
            id: searchHeader
            width: parent.width
            height: 44
            spacing: 6

            Glyph {
                Layout.leftMargin: 14
                Layout.preferredWidth: 16
                Layout.preferredHeight: 16
                path: Icons.search
                color: bar.look ? bar.look.muted : AppTheme.ink3
            }
            TextInput {
                id: input
                Layout.fillWidth: true
                Layout.minimumWidth: 140
                Layout.leftMargin: 4
                color: bar.look ? bar.look.fg : AppTheme.ink1
                selectionColor: Ui.tint(bar.look ? bar.look.link : AppTheme.accentInk, 0.4)
                selectedTextColor: bar.look ? bar.look.fg : AppTheme.ink1
                font.pixelSize: 13
                clip: true
                Accessible.role: Accessible.EditableText
                Accessible.name: placeholderLabel.text
                onTextEdited: {
                    bar.expanded = true
                    bar.pendingJump = false
                    if (!AppBookSearch.byMeaning)
                        typing.restart()
                }
                onActiveFocusChanged: if (activeFocus) bar.expanded = true
                Keys.onReturnPressed: (event) => bar.submit((event.modifiers & Qt.ShiftModifier) !== 0)
                Keys.onEnterPressed: (event) => bar.submit((event.modifiers & Qt.ShiftModifier) !== 0)
                Keys.onEscapePressed: bar.close()
                Keys.onDownPressed: list.forceActiveFocus()

                Label {
                    id: placeholderLabel
                    anchors.verticalCenter: parent.verticalCenter
                    width: parent.width
                    visible: !input.text
                    text: AppBookSearch.byMeaning
                          ? (AppBookSearch.spoilerFree ? qsTr("Describe what you're looking for (up to here)")
                                                       : qsTr("Describe what you're looking for"))
                          : qsTr("Search in the book")
                    color: bar.look ? bar.look.muted : AppTheme.ink3
                    font.pixelSize: 13
                    elide: Text.ElideRight
                }
            }
            // Words, or meaning (26 px pill).
            AbstractButton {
                id: meaning
                visible: AppBookSearch.canSearchByMeaning
                implicitHeight: 26
                implicitWidth: meaningLabel.implicitWidth + 18
                hoverEnabled: true
                focusPolicy: Qt.TabFocus
                Accessible.role: Accessible.CheckBox
                Accessible.name: qsTr("Search by meaning")
                Accessible.checked: AppBookSearch.byMeaning
                onClicked: {
                    typing.stop()
                    bar.pendingJump = false
                    const turningOn = !AppBookSearch.byMeaning
                    AppBookSearch.byMeaning = turningOn
                    if (!turningOn && input.text.trim().length >= 2)
                        AppBookSearch.find(input.text)
                    input.forceActiveFocus()
                }
                ToolTip.visible: meaning.hovered
                ToolTip.delay: 500
                ToolTip.text: qsTr("Find passages by what they're about, not their words. %1.").arg(AppBookSearch.where)
                background: Rectangle {
                    radius: Ui.radius(7, AppTheme.radius)
                    color: AppBookSearch.byMeaning ? Ui.tint(bar.look ? bar.look.link : AppTheme.accentInk, 0.20)
                         : meaning.hovered ? Ui.tint(bar.look ? bar.look.fg : AppTheme.ink1, 0.08)
                         : Ui.tint(bar.look ? bar.look.fg : AppTheme.ink1, 0.04)
                    border.width: AppBookSearch.byMeaning ? 1 : 0
                    border.color: bar.look ? bar.look.link : AppTheme.accentInk
                }
                contentItem: Label {
                    id: meaningLabel
                    text: qsTr("By meaning")
                    color: AppBookSearch.byMeaning
                           ? (bar.look ? bar.look.fg : AppTheme.ink1)
                           : (bar.look ? bar.look.muted : AppTheme.ink3)
                    font.pixelSize: 12
                    font.weight: Font.Medium
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }
            }
            // Optional spoiler shield for semantic search (26 px pill).
            AbstractButton {
                id: spoilerShield
                visible: AppBookSearch.canSearchByMeaning && AppBookSearch.byMeaning
                implicitHeight: 26
                implicitWidth: shieldRow.implicitWidth + 16
                hoverEnabled: true
                focusPolicy: Qt.TabFocus
                Accessible.role: Accessible.CheckBox
                Accessible.name: qsTr("Spoiler shield: search only up to current page")
                Accessible.checked: AppBookSearch.spoilerFree
                onClicked: {
                    AppBookSearch.spoilerFree = !AppBookSearch.spoilerFree
                    input.forceActiveFocus()
                }
                ToolTip.visible: spoilerShield.hovered
                ToolTip.delay: 500
                ToolTip.text: AppBookSearch.spoilerFree
                              ? qsTr("Spoiler shield on: searching only up to your current page.")
                              : qsTr("Limit semantic search to chapters up to your current page so nothing ahead is spoiled.")
                background: Rectangle {
                    radius: Ui.radius(7, AppTheme.radius)
                    color: AppBookSearch.spoilerFree ? Ui.tint(bar.look ? bar.look.link : AppTheme.accentInk, 0.20)
                         : spoilerShield.hovered ? Ui.tint(bar.look ? bar.look.fg : AppTheme.ink1, 0.08)
                         : Ui.tint(bar.look ? bar.look.fg : AppTheme.ink1, 0.04)
                    border.width: AppBookSearch.spoilerFree ? 1 : 0
                    border.color: bar.look ? bar.look.link : AppTheme.accentInk
                }
                contentItem: Item {
                    Row {
                        id: shieldRow
                        anchors.centerIn: parent
                        spacing: 5
                        Glyph {
                            anchors.verticalCenter: parent.verticalCenter
                            width: 12
                            height: 12
                            path: Icons.shieldCheck
                            color: AppBookSearch.spoilerFree
                                   ? (bar.look ? bar.look.link : AppTheme.accentInk)
                                   : (bar.look ? bar.look.muted : AppTheme.ink3)
                        }
                        Label {
                            anchors.verticalCenter: parent.verticalCenter
                            text: qsTr("Up to here")
                            color: AppBookSearch.spoilerFree
                                   ? (bar.look ? bar.look.fg : AppTheme.ink1)
                                   : (bar.look ? bar.look.muted : AppTheme.ink3)
                            font.pixelSize: 12
                            font.weight: Font.Medium
                        }
                    }
                }
            }
            Label {
                Layout.maximumWidth: 180
                elide: Text.ElideRight
                text: AppBookSearch.preparing !== "" ? AppBookSearch.preparing
                    : AppBookSearch.searching ? qsTr("Searching…")
                    : AppBookSearch.query.length < 2 ? ""
                    : AppBookSearch.count === 0 ? (AppBookSearch.byMeaning && AppBookSearch.query.length < 3 ? "" : qsTr("Not found"))
                    : AppBookSearch.current >= 0 && AppTranslator.language !== ""
                      ? qsTr("%1 of %2").arg(Number(AppBookSearch.current + 1).toLocaleString(Qt.locale(), 'f', 0))
                                        .arg(Number(AppBookSearch.count).toLocaleString(Qt.locale(), 'f', 0) + (AppBookSearch.capped ? "+" : ""))
                    : qsTr("%Ln found", "", AppBookSearch.count) + (AppBookSearch.capped ? "+" : "")
                color: bar.look ? bar.look.muted : AppTheme.ink3
                font.pixelSize: 12
                font.features: ({ "tnum": 1 })
            }
            IconButton {
                glyph: Icons.chevronLeft
                rotation: 90
                look: bar.look
                enabled: AppBookSearch.count > 0
                tip: qsTr("Previous (⇧N)")
                onClicked: bar.previous()
            }
            IconButton {
                glyph: Icons.chevronRight
                rotation: 90
                look: bar.look
                enabled: AppBookSearch.count > 0
                tip: qsTr("Next (N)")
                onClicked: bar.next()
            }
            IconButton {
                Layout.rightMargin: 8
                glyph: Icons.close
                look: bar.look
                tone: bar.look ? bar.look.muted : AppTheme.ink3
                tip: qsTr("Close (Esc)")
                onClicked: bar.close()
            }
        }

        Label {
            id: note
            anchors.top: searchHeader.bottom
            x: 16
            width: parent.width - 32
            visible: bar.expanded && AppBookSearch.capped && !AppBookSearch.searching
            text: qsTr("Showing the first %Ln. A few more words will narrow it down.", "", AppBookSearch.count)
            color: bar.look ? bar.look.muted : AppTheme.ink3
            font.pixelSize: 12
            wrapMode: Text.Wrap
        }

        ListView {
            id: list
            anchors.top: note.visible ? note.bottom : searchHeader.bottom
            anchors.topMargin: note.visible ? 6 : 0
            x: 6
            width: parent.width - 12
            height: Math.min(contentHeight, bar.parent ? bar.parent.height * 0.55 : 400)
            visible: bar.expanded
            clip: true
            model: AppBookSearch.results
            currentIndex: AppBookSearch.current
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar {}
            keyNavigationEnabled: true

            Accessible.role: Accessible.List
            Accessible.name: qsTr("Search results")

            Keys.onReturnPressed: { bar.jump(list.currentIndex); bar.fold() }
            Keys.onEnterPressed: { bar.jump(list.currentIndex); bar.fold() }
            Keys.onEscapePressed: bar.close()
            Keys.onUpPressed: list.currentIndex <= 0 ? input.forceActiveFocus() : list.decrementCurrentIndex()

            delegate: Column {
                id: row
                required property var modelData
                required property int index
                readonly property bool firstInChapter: row.index === 0
                    || (AppBookSearch.results[row.index - 1] && AppBookSearch.results[row.index - 1].chapter !== row.modelData.chapter)
                width: ListView.view ? ListView.view.width : list.width

                Label {
                    visible: row.firstInChapter
                    width: parent.width
                    topPadding: row.index === 0 ? 4 : 12
                    bottomPadding: 4
                    leftPadding: 12
                    text: AppReader.titleOfChapter(row.modelData.chapter)
                          || (AppReader.format === "pdf"
                              ? qsTr("p. %1").arg(AppReader.pdfPageLabel(row.modelData.chapter) || (row.modelData.chapter + 1))
                              : qsTr("Chapter %1").arg(row.modelData.chapter + 1))
                    color: bar.look ? bar.look.muted : AppTheme.ink3
                    font.pixelSize: 11
                    font.weight: Font.DemiBold
                    font.letterSpacing: 0.22
                    elide: Text.ElideRight
                }
                AbstractButton {
                    id: hitButton
                    width: parent.width
                    implicitHeight: hitContent.implicitHeight + 14
                    hoverEnabled: true
                    focusPolicy: Qt.NoFocus
                    Accessible.role: Accessible.ListItem
                    Accessible.name: String(row.modelData.before || "") + String(row.modelData.match || "") + String(row.modelData.after || "")
                    onClicked: { bar.jump(row.index); bar.fold() }
                    background: Rectangle {
                        radius: Ui.radius(7, AppTheme.radius)
                        color: row.index === AppBookSearch.current || (row.ListView.isCurrentItem && list.activeFocus)
                               ? Ui.tint(bar.look ? bar.look.link : AppTheme.accentInk, 0.16)
                               : hitButton.hovered ? Ui.tint(bar.look ? bar.look.fg : AppTheme.ink1, 0.06) : "transparent"
                    }
                    contentItem: RowLayout {
                        id: hitContent
                        spacing: 8
                        Label {
                            id: snippet
                            Layout.fillWidth: true
                            leftPadding: 12
                            rightPadding: badgeRow.visible ? 0 : 12
                            textFormat: Text.StyledText
                            text: bar.escaped(row.modelData.before) + "<b>" + bar.escaped(row.modelData.match) + "</b>"
                                  + bar.escaped(row.modelData.after)
                            color: bar.look ? bar.look.fg : AppTheme.ink1
                            font.pixelSize: 13
                            font.family: "Literata"
                            wrapMode: Text.Wrap
                            maximumLineCount: 2
                            elide: Text.ElideRight
                        }
                        Row {
                            id: badgeRow
                            visible: AppBookSearch.byMeaning && !!row.modelData.matchKind
                            Layout.alignment: Qt.AlignTop
                            Layout.rightMargin: 10
                            Layout.topMargin: 2
                            spacing: 4
                            Rectangle {
                                visible: !!row.modelData.matchKind
                                height: 18
                                width: modeBadge.implicitWidth + 10
                                radius: Ui.radius(9, AppTheme.radius)
                                color: row.modelData.matchKind === "hybrid"
                                       ? Ui.tint(bar.look ? bar.look.link : AppTheme.accentInk, 0.18)
                                       : Ui.tint(bar.look ? bar.look.fg : AppTheme.ink1, 0.07)
                                Label {
                                    id: modeBadge
                                    anchors.centerIn: parent
                                    text: row.modelData.matchKind === "hybrid" ? qsTr("Match")
                                        : row.modelData.matchKind === "semantic" ? qsTr("Meaning")
                                        : qsTr("Words")
                                    color: row.modelData.matchKind === "hybrid"
                                           ? (bar.look ? bar.look.link : AppTheme.accentInk)
                                           : (bar.look ? bar.look.muted : AppTheme.ink3)
                                    font.pixelSize: 10
                                    font.weight: Font.Medium
                                }
                            }
                            Rectangle {
                                visible: Number(row.modelData.score) > 0 && Number(row.modelData.score) <= 1.0
                                height: 18
                                width: scoreBadge.implicitWidth + 10
                                radius: Ui.radius(9, AppTheme.radius)
                                color: Ui.tint(bar.look ? bar.look.fg : AppTheme.ink1, 0.06)
                                Label {
                                    id: scoreBadge
                                    anchors.centerIn: parent
                                    text: qsTr("%1%").arg(Math.round((Number(row.modelData.score) || 0) * 100))
                                    color: bar.look ? bar.look.muted : AppTheme.ink3
                                    font.pixelSize: 10
                                    font.features: ({ "tnum": 1 })
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}
