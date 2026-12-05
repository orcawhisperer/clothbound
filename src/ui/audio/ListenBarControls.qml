import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ClothboundCore
import "../components"
import "../library"

import "../components/Icons.js" as Icons
import "../components/Ui.js" as Ui

// Shared dark-charcoal controls, chips, chapter scrubber, and popovers for
// ListenBar (unifying resting and expanded layers with zero duplication).
QtObject {
    id: controlsRoot

    component DeckHelpers: QtObject {
        function formatClock(secs: real): string {
            const total = Math.max(0, Math.floor(secs))
            const h = Math.floor(total / 3600)
            const m = Math.floor((total % 3600) / 60)
            const s = total % 60
            const ss = s < 10 ? "0" + s : String(s)
            if (h > 0)
                return h + ":" + (m < 10 ? "0" + m : String(m)) + ":" + ss
            return m + ":" + ss
        }

        function formatRate(rate: real): string {
            const rounded = Math.round(rate * 100) / 100
            const decimals = Math.round(rounded * 100) % 10 !== 0 ? 2 : 1
            return Number(rounded).toLocaleString(Qt.locale(), 'f', decimals) + "×"
        }
    }

    // Optional compact book cover thumbnail (clicks back into the open book).
    component CoverThumbButton: AbstractButton {
        id: coverBtn
        property bool showSpineShadow: false
        property bool showTip: true
        property int coverMargin: 0
        hoverEnabled: true
        focusPolicy: Qt.TabFocus
        Accessible.role: Accessible.Button
        Accessible.name: qsTr("Back to the book")
        background: Rectangle {
            radius: Ui.radius(4, AppTheme.radius)
            color: "transparent"
            border.width: coverBtn.visualFocus ? 2 : 0
            border.color: AppTheme.accent
        }
        contentItem: Item {
            CoverImage {
                anchors.fill: parent
                anchors.margins: coverBtn.coverMargin
                source: AppReader.bookId > 0 ? AppLibrary.coverUrl(AppReader.bookId) : ""
                title: AppReader.title
                author: AppReader.author
                format: AppReader.format
                radius: Ui.radius(3, AppTheme.radius)
            }
            Rectangle {
                visible: coverBtn.showSpineShadow
                anchors.left: parent.left
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                width: 2
                color: Qt.rgba(0, 0, 0, 0.30)
            }
        }
        HoverHandler { cursorShape: Qt.PointingHandCursor }
        ToolTip.visible: coverBtn.hovered && coverBtn.showTip
        ToolTip.text: qsTr("Back to the book")
        ToolTip.delay: 500
    }

    // Concentric accent Play/Pause circle shared by resting (32 px) and expanded (36 px) layers.
    component PlayButton: AbstractButton {
        id: playControl
        property int buttonSize: 36
        property int glyphSize: 15
        property int spinnerSize: 20
        property int focusMargin: -3
        property bool showTip: true
        property color focusRingColor: "#F2EFE9"

        implicitWidth: playControl.buttonSize
        implicitHeight: playControl.buttonSize
        hoverEnabled: true
        focusPolicy: Qt.TabFocus
        Accessible.role: Accessible.Button
        Accessible.name: AppNarration.playing ? qsTr("Pause") : qsTr("Play")
        scale: playControl.pressed && !AppTheme.reducedMotion ? 0.94 : 1.0
        Behavior on scale {
            enabled: !AppTheme.reducedMotion
            NumberAnimation { duration: 90; easing.type: Easing.OutCubic }
        }
        onClicked: AppNarration.toggle()
        background: Rectangle {
            radius: playControl.buttonSize / 2
            color: playControl.pressed ? Qt.darker(AppTheme.accent, 1.1)
                 : playControl.hovered ? Qt.lighter(AppTheme.accent, 1.07) : AppTheme.accent
            Behavior on color { enabled: !AppTheme.reducedMotion; ColorAnimation { duration: 100 } }
            Rectangle {
                anchors.fill: parent
                anchors.margins: playControl.focusMargin
                visible: playControl.visualFocus
                radius: playControl.buttonSize / 2 - playControl.focusMargin
                color: "transparent"
                border.width: 2
                border.color: playControl.focusRingColor
            }
        }
        contentItem: Item {
            Glyph {
                anchors.centerIn: parent
                anchors.horizontalCenterOffset: AppNarration.playing ? 0 : 1
                width: playControl.glyphSize
                height: playControl.glyphSize
                visible: !(AppNarration.playing && (AppNarration.buffering || AppNarration.preparing))
                path: AppNarration.playing ? Icons.pauseSolid : Icons.playSolid
                filled: true
                color: AppTheme.accentOn
            }
            BusyIndicator {
                id: playSpinner
                anchors.centerIn: parent
                visible: (AppNarration.buffering || AppNarration.preparing) && AppNarration.playing
                running: playSpinner.visible
                implicitWidth: playControl.spinnerSize
                implicitHeight: playControl.spinnerSize
                palette.highlight: AppTheme.accentOn
            }
        }
        HoverHandler { cursorShape: Qt.PointingHandCursor }
        ToolTip.visible: playControl.hovered && playControl.showTip
        ToolTip.text: AppNarration.playing ? qsTr("Pause (P)") : qsTr("Play (P)")
        ToolTip.delay: 600
    }

    // Voice switcher chip: provenance dot + elided narrator/book label + chevron.
    component VoiceChipButton: AbstractButton {
        id: voiceChip
        property string labelText: ""
        property string accessibleLabel: ""
        property string tipText: ""
        property color dotColor: AppTheme.positive
        property color fgColor: "#F2EFE9"
        property color softColor: "#CFC9BE"
        property color mutedColor: "#A9A296"
        property color fillColor: Qt.rgba(1, 1, 1, 0.08)
        property color hoverColor: Qt.rgba(1, 1, 1, 0.14)
        property int labelPixelSize: 12
        property int pillRadius: 14
        property int itemSpacing: 6
        property int naturalPad: 12
        property bool showTip: true

        readonly property real naturalW: 6 + 6 + voiceChip.itemSpacing + chipLabel.implicitWidth
                                       + voiceChip.itemSpacing + chipChevron.width + voiceChip.naturalPad
        hoverEnabled: true
        focusPolicy: Qt.TabFocus
        Accessible.role: Accessible.Button
        Accessible.name: voiceChip.accessibleLabel
        background: Rectangle {
            x: 0
            width: Math.min(voiceChip.width, voiceChip.naturalW)
            height: voiceChip.height
            radius: Ui.radius(voiceChip.pillRadius, AppTheme.radius)
            color: voiceChip.pressed ? voiceChip.hoverColor
                 : voiceChip.hovered ? voiceChip.fillColor : "transparent"
            Behavior on color { enabled: !AppTheme.reducedMotion; ColorAnimation { duration: 100 } }
            Rectangle {
                anchors.fill: parent
                anchors.margins: -2
                visible: voiceChip.visualFocus
                radius: Ui.radius(voiceChip.pillRadius + 2, AppTheme.radius)
                color: "transparent"
                border.width: 2
                border.color: AppTheme.accent
            }
        }
        contentItem: Item {
            clip: true
            Row {
                x: 6
                anchors.verticalCenter: parent.verticalCenter
                spacing: voiceChip.itemSpacing
                Rectangle {
                    anchors.verticalCenter: parent.verticalCenter
                    width: 6
                    height: 6
                    radius: 3
                    color: voiceChip.dotColor
                }
                Label {
                    id: chipLabel
                    anchors.verticalCenter: parent.verticalCenter
                    readonly property real maxTextW: Math.max(20, voiceChip.width - 12 - voiceChip.itemSpacing * 2 - chipChevron.width - 10)
                    width: Math.min(chipLabel.implicitWidth, chipLabel.maxTextW)
                    text: voiceChip.labelText
                    color: voiceChip.hovered ? voiceChip.fgColor : voiceChip.softColor
                    font.pixelSize: voiceChip.labelPixelSize
                    font.weight: Font.Medium
                    elide: Text.ElideRight
                }
                Glyph {
                    id: chipChevron
                    anchors.verticalCenter: parent.verticalCenter
                    width: 10
                    height: 10
                    stroke: 2.0
                    path: Icons.chevronsUpDown
                    color: voiceChip.hovered ? voiceChip.softColor : voiceChip.mutedColor
                }
            }
        }
        HoverHandler { cursorShape: Qt.PointingHandCursor }
        ToolTip.visible: voiceChip.hovered && voiceChip.showTip
        ToolTip.text: voiceChip.tipText
        ToolTip.delay: 600
    }

    // Accent-tinted Follow-page pill when user scrolled away from the voice.
    component FollowChipButton: AbstractButton {
        id: followChip
        property int chipHeight: 26
        property int glyphSize: 11
        property int hPad: 14
        property color fgColor: "#F2EFE9"
        property bool showTip: true

        implicitHeight: followChip.chipHeight
        implicitWidth: followRow.implicitWidth + followChip.hPad
        hoverEnabled: true
        focusPolicy: Qt.TabFocus
        Accessible.role: Accessible.Button
        Accessible.name: qsTr("Back to the voice")
        background: Rectangle {
            radius: Ui.radius(followChip.chipHeight / 2, AppTheme.radius)
            color: followChip.pressed ? Ui.tint(AppTheme.accent, 0.32)
                 : followChip.hovered ? Ui.tint(AppTheme.accent, 0.24) : Ui.tint(AppTheme.accent, 0.16)
            border.width: 1
            border.color: Ui.tint(AppTheme.accent, 0.36)
            Rectangle {
                anchors.fill: parent
                anchors.margins: -2
                visible: followChip.visualFocus
                radius: Ui.radius(followChip.chipHeight / 2 + 2, AppTheme.radius)
                color: "transparent"
                border.width: 2
                border.color: AppTheme.accent
            }
        }
        contentItem: Item {
            Row {
                id: followRow
                anchors.centerIn: parent
                spacing: 4
                Glyph {
                    anchors.verticalCenter: parent.verticalCenter
                    width: followChip.glyphSize
                    height: followChip.glyphSize
                    stroke: 2.1
                    path: Icons.waveform
                    color: followChip.fgColor
                }
                Label {
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("Follow")
                    color: followChip.fgColor
                    font.pixelSize: 11
                    font.weight: Font.DemiBold
                }
            }
        }
        HoverHandler { cursorShape: Qt.PointingHandCursor }
        ToolTip.visible: followChip.hovered && followChip.showTip
        ToolTip.text: qsTr("Back to the voice")
        ToolTip.delay: 500
    }

    // Pinned-width playback rate pill (44 px so 1.0× ↔ 1.25× never jitters).
    component RateChipButton: AbstractButton {
        id: rateChip
        property string rateText: "1.0×"
        property bool menuOpened: false
        property bool showTip: true
        property int pillRadius: 13
        property int pillHeight: 26
        property bool borderedWhenOpen: false
        property color fgColor: "#F2EFE9"
        property color idleFill: Qt.rgba(1, 1, 1, 0.08)
        property color hoverFill: Qt.rgba(1, 1, 1, 0.14)
        property color pressedFill: Qt.rgba(1, 1, 1, 0.20)

        implicitWidth: 44
        implicitHeight: rateChip.pillHeight
        hoverEnabled: true
        focusPolicy: Qt.TabFocus
        Accessible.role: Accessible.Button
        Accessible.name: qsTr("Speed %1").arg(rateChip.rateText)
        background: Rectangle {
            radius: Ui.radius(rateChip.pillRadius, AppTheme.radius)
            color: rateChip.menuOpened ? rateChip.hoverFill
                 : rateChip.pressed ? rateChip.pressedFill
                 : rateChip.hovered ? rateChip.hoverFill : rateChip.idleFill
            border.width: rateChip.borderedWhenOpen && rateChip.menuOpened ? 1 : 0
            border.color: Qt.rgba(1, 1, 1, 0.14)
            Rectangle {
                anchors.fill: parent
                anchors.margins: -2
                visible: rateChip.visualFocus
                radius: Ui.radius(rateChip.pillRadius + 2, AppTheme.radius)
                color: "transparent"
                border.width: 2
                border.color: AppTheme.accent
            }
        }
        contentItem: Label {
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            text: rateChip.rateText
            color: rateChip.fgColor
            font.pixelSize: 12
            font.weight: Font.DemiBold
            font.features: ({ "tnum": 1 })
        }
        HoverHandler { cursorShape: Qt.PointingHandCursor }
        ToolTip.visible: rateChip.hovered && !rateChip.menuOpened && rateChip.showTip
        ToolTip.text: qsTr("Playback speed (< and >)")
        ToolTip.delay: 600
    }

    // Quiet dark-charcoal icon button (Prev/Next sentence, Background tray, Stop).
    component DeckIconButton: AbstractButton {
        id: iconBtn
        property string iconPath: ""
        property bool iconFilled: false
        property int iconSize: 14
        property real iconStroke: 1.8
        property int buttonRadius: 7
        property bool roundRadius: false
        property string accessibleLabel: ""
        property string tipText: ""
        property bool showTip: true
        property color fgColor: "#F2EFE9"
        property color idleColor: "#CFC9BE"
        property color fillColor: Qt.rgba(1, 1, 1, 0.08)
        property color pressedColor: Qt.rgba(1, 1, 1, 0.20)

        implicitWidth: 28
        implicitHeight: 28
        hoverEnabled: true
        focusPolicy: Qt.TabFocus
        Accessible.role: Accessible.Button
        Accessible.name: iconBtn.accessibleLabel
        background: Rectangle {
            radius: iconBtn.roundRadius ? 14 : Ui.radius(iconBtn.buttonRadius, AppTheme.radius)
            color: iconBtn.pressed ? iconBtn.pressedColor
                 : iconBtn.hovered ? iconBtn.fillColor : "transparent"
            Rectangle {
                anchors.fill: parent
                anchors.margins: -2
                visible: iconBtn.visualFocus
                radius: iconBtn.roundRadius ? 16 : Ui.radius(iconBtn.buttonRadius + 2, AppTheme.radius)
                color: "transparent"
                border.width: 2
                border.color: AppTheme.accent
            }
        }
        contentItem: Item {
            Glyph {
                anchors.centerIn: parent
                width: iconBtn.iconSize
                height: iconBtn.iconSize
                stroke: iconBtn.iconStroke
                path: iconBtn.iconPath
                filled: iconBtn.iconFilled
                color: iconBtn.hovered ? iconBtn.fgColor : iconBtn.idleColor
            }
        }
        HoverHandler { cursorShape: Qt.PointingHandCursor }
        ToolTip.visible: iconBtn.hovered && iconBtn.showTip && iconBtn.tipText !== ""
        ToolTip.text: iconBtn.tipText
        ToolTip.delay: 600
    }

    // Curved ±15s skip button.
    component Skip15Button: AbstractButton {
        id: skipBtn
        property string iconPath: ""
        property string accessibleLabel: ""
        property string tipText: ""
        property color fgColor: "#F2EFE9"
        property color subColor: "#B9B3A8"
        property color fillColor: Qt.rgba(1, 1, 1, 0.08)
        property color pressedColor: Qt.rgba(1, 1, 1, 0.20)

        implicitWidth: 36
        implicitHeight: 28
        hoverEnabled: true
        focusPolicy: Qt.TabFocus
        Accessible.role: Accessible.Button
        Accessible.name: skipBtn.accessibleLabel
        background: Rectangle {
            radius: Ui.radius(7, AppTheme.radius)
            color: skipBtn.pressed ? skipBtn.pressedColor
                 : skipBtn.hovered ? skipBtn.fillColor : "transparent"
            Rectangle {
                anchors.fill: parent
                anchors.margins: -2
                visible: skipBtn.visualFocus
                radius: Ui.radius(9, AppTheme.radius)
                color: "transparent"
                border.width: 2
                border.color: AppTheme.accent
            }
        }
        contentItem: Item {
            Row {
                anchors.centerIn: parent
                spacing: 2
                Glyph {
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.verticalCenterOffset: -0.5
                    width: 12
                    height: 12
                    stroke: 2.0
                    path: skipBtn.iconPath
                    color: skipBtn.hovered ? skipBtn.fgColor : skipBtn.subColor
                }
                Label {
                    anchors.verticalCenter: parent.verticalCenter
                    text: "15"
                    color: skipBtn.hovered ? skipBtn.fgColor : skipBtn.subColor
                    font.pixelSize: 11
                    font.weight: Font.DemiBold
                    font.features: ({ "tnum": 1 })
                }
            }
        }
        HoverHandler { cursorShape: Qt.PointingHandCursor }
        ToolTip.visible: skipBtn.hovered
        ToolTip.text: skipBtn.tipText
        ToolTip.delay: 600
    }

    // Row 2: interactive chapter audio timeline & keyboard/pointer scrubber.
    component ChapterTimeline: RowLayout {
        id: timeline
        property real barWidth: 544
        property real totalSec: 0
        property real elapsedSec: 0
        property real playbackFrac: 0
        property color deckFg: "#F2EFE9"
        property color deckMuted: "#A9A296"

        readonly property bool dragging: scrubberItem.dragging
        readonly property real displayFrac: scrubberItem.dragging ? scrubberItem.dragFrac : timeline.playbackFrac
        readonly property real shownElapsed: scrubberItem.dragging ? scrubberItem.dragFrac * timeline.totalSec : timeline.elapsedSec
        readonly property real shownRemaining: Math.max(0, timeline.totalSec - timeline.shownElapsed)
        readonly property string chapterName: AppReader.titleOfChapter(AppNarration.chapter)
        readonly property real scrubberX: scrubberItem.x
        readonly property real scrubberWidth: scrubberItem.width

        DeckHelpers { id: timeFmt }

        function cancelDrag() { scrubberItem.dragging = false }

        spacing: 10

        Label {
            Layout.minimumWidth: timeline.totalSec >= 3600 ? 44 : 32
            horizontalAlignment: Text.AlignRight
            text: timeFmt.formatClock(timeline.shownElapsed)
            color: scrubberItem.dragging ? timeline.deckFg : timeline.deckMuted
            font.pixelSize: 11
            font.features: ({ "tnum": 1 })
        }

        Item {
            id: scrubberItem
            Layout.fillWidth: true
            implicitHeight: 18
            activeFocusOnTab: AppNarration.durationUs > 0
            Accessible.role: Accessible.Slider
            Accessible.name: qsTr("Chapter timeline")
            property bool dragging: false
            property real dragFrac: 0

            function fracAt(px: real): real {
                return scrubberItem.width > 0 ? Math.max(0, Math.min(1, px / scrubberItem.width)) : 0
            }

            Keys.onLeftPressed: (event) => { AppNarration.skipSeconds(-15); event.accepted = true }
            Keys.onRightPressed: (event) => { AppNarration.skipSeconds(15); event.accepted = true }

            Rectangle {
                anchors.fill: parent
                anchors.margins: -2
                visible: scrubberItem.activeFocus
                radius: Ui.radius(6, AppTheme.radius)
                color: "transparent"
                border.width: 1.5
                border.color: AppTheme.accent
            }

            Rectangle {
                id: trackRect
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                height: scrubMouse.containsMouse || scrubberItem.dragging ? 4 : 3
                radius: trackRect.height / 2
                color: Qt.rgba(1, 1, 1, 0.12)

                Rectangle {
                    width: trackRect.width * timeline.displayFrac
                    height: trackRect.height
                    radius: trackRect.radius
                    color: AppTheme.accent
                }
            }

            Rectangle {
                id: scrubKnob
                visible: AppNarration.durationUs > 0 && (scrubMouse.containsMouse || scrubberItem.dragging || scrubberItem.activeFocus)
                x: Math.max(0, Math.min(scrubberItem.width - scrubKnob.width, scrubberItem.width * timeline.displayFrac - scrubKnob.width / 2))
                anchors.verticalCenter: parent.verticalCenter
                width: scrubberItem.dragging ? 12 : 10
                height: scrubKnob.width
                radius: scrubKnob.width / 2
                color: timeline.deckFg
                border.width: 2
                border.color: AppTheme.accent
            }

            MouseArea {
                id: scrubMouse
                anchors.fill: parent
                hoverEnabled: true
                enabled: AppNarration.durationUs > 0
                cursorShape: scrubMouse.enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                onPressed: (mouse) => {
                    scrubberItem.dragging = true
                    scrubberItem.dragFrac = scrubberItem.fracAt(mouse.x)
                }
                onPositionChanged: (mouse) => {
                    if (scrubberItem.dragging)
                        scrubberItem.dragFrac = scrubberItem.fracAt(mouse.x)
                }
                onReleased: (mouse) => {
                    if (!scrubberItem.dragging)
                        return
                    const frac = scrubberItem.fracAt(mouse.x)
                    if (AppNarration.durationUs > 0)
                        AppNarration.seekToUs(Math.round(frac * AppNarration.durationUs))
                    scrubberItem.dragging = false
                }
                onCanceled: scrubberItem.dragging = false
            }
        }

        RowLayout {
            spacing: 4
            Layout.maximumWidth: Math.max(88, timeline.barWidth * 0.36)
            Label {
                Layout.minimumWidth: timeline.totalSec >= 3600 ? 50 : 38
                horizontalAlignment: Text.AlignRight
                text: timeline.totalSec > 0 ? "−" + timeFmt.formatClock(timeline.shownRemaining) : "−0:00"
                color: timeline.deckMuted
                font.pixelSize: 11
                font.features: ({ "tnum": 1 })
            }
            Label {
                visible: timeline.chapterName !== "" && timeline.barWidth >= 480
                Layout.fillWidth: true
                Layout.maximumWidth: Math.max(56, timeline.barWidth * 0.22)
                text: "· " + timeline.chapterName
                color: timeline.deckMuted
                font.pixelSize: 11
                elide: Text.ElideRight
            }
        }
    }

    // Speed popover shared by resting & expanded rate buttons.
    component SpeedMenuPopup: Popup {
        id: sMenu
        property color deckMenuBg: "#1F1E1C"
        property color deckFg: "#F2EFE9"
        property color deckFill: Qt.rgba(1, 1, 1, 0.08)
        property color deckHover: Qt.rgba(1, 1, 1, 0.14)
        property color deckPressed: Qt.rgba(1, 1, 1, 0.20)

        DeckHelpers { id: rateFmt }

        width: 196
        padding: 6
        background: Rectangle {
            id: speedBg
            radius: Ui.radius(10, AppTheme.radius)
            color: sMenu.deckMenuBg
            border.width: 1
            border.color: Qt.rgba(1, 1, 1, 0.12)
            Rectangle {
                z: -1
                anchors.fill: parent
                anchors.topMargin: 6
                anchors.bottomMargin: -6
                anchors.leftMargin: -3
                anchors.rightMargin: -3
                radius: speedBg.radius > 0 ? speedBg.radius + 2 : 0
                color: Qt.rgba(0, 0, 0, 0.32)
            }
        }
        contentItem: Column {
            spacing: 2
            RowLayout {
                width: parent.width
                spacing: 4
                AbstractButton {
                    id: slowerBtn
                    Layout.preferredWidth: 32
                    Layout.preferredHeight: 28
                    enabled: AppNarration.rate > 0.755
                    hoverEnabled: true
                    focusPolicy: Qt.TabFocus
                    opacity: slowerBtn.enabled ? 1 : 0.35
                    Accessible.role: Accessible.Button
                    Accessible.name: qsTr("Slower")
                    onClicked: AppNarration.rate = AppNarration.rate - 0.05
                    background: Rectangle {
                        radius: Ui.radius(6, AppTheme.radius)
                        color: slowerBtn.pressed ? sMenu.deckPressed : slowerBtn.hovered ? sMenu.deckHover : sMenu.deckFill
                    }
                    contentItem: Label { text: "−"; color: sMenu.deckFg; font.pixelSize: 15; horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter }
                }
                Label {
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignHCenter
                    text: rateFmt.formatRate(AppNarration.rate)
                    color: sMenu.deckFg
                    font.pixelSize: 13
                    font.weight: Font.DemiBold
                    font.features: ({ "tnum": 1 })
                }
                AbstractButton {
                    id: fasterBtn
                    Layout.preferredWidth: 32
                    Layout.preferredHeight: 28
                    enabled: AppNarration.rate < 1.995
                    hoverEnabled: true
                    focusPolicy: Qt.TabFocus
                    opacity: fasterBtn.enabled ? 1 : 0.35
                    Accessible.role: Accessible.Button
                    Accessible.name: qsTr("Faster")
                    onClicked: AppNarration.rate = AppNarration.rate + 0.05
                    background: Rectangle {
                        radius: Ui.radius(6, AppTheme.radius)
                        color: fasterBtn.pressed ? sMenu.deckPressed : fasterBtn.hovered ? sMenu.deckHover : sMenu.deckFill
                    }
                    contentItem: Label { text: "+"; color: sMenu.deckFg; font.pixelSize: 15; horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter }
                }
            }
            Rectangle { width: parent.width; height: 1; color: Qt.rgba(1, 1, 1, 0.08) }
            MenuRow { text: rateFmt.formatRate(0.75); checked: Math.abs(AppNarration.rate - 0.75) < 0.015; onClicked: { AppNarration.rate = 0.75; sMenu.close() } }
            MenuRow { text: rateFmt.formatRate(0.9); checked: Math.abs(AppNarration.rate - 0.9) < 0.015; onClicked: { AppNarration.rate = 0.9; sMenu.close() } }
            MenuRow { text: rateFmt.formatRate(1.0); hint: qsTr("Normal"); checked: Math.abs(AppNarration.rate - 1.0) < 0.015; onClicked: { AppNarration.rate = 1.0; sMenu.close() } }
            MenuRow { text: rateFmt.formatRate(1.1); checked: Math.abs(AppNarration.rate - 1.1) < 0.015; onClicked: { AppNarration.rate = 1.1; sMenu.close() } }
            MenuRow { text: rateFmt.formatRate(1.25); checked: Math.abs(AppNarration.rate - 1.25) < 0.015; onClicked: { AppNarration.rate = 1.25; sMenu.close() } }
            MenuRow { text: rateFmt.formatRate(1.5); checked: Math.abs(AppNarration.rate - 1.5) < 0.015; onClicked: { AppNarration.rate = 1.5; sMenu.close() } }
            MenuRow { text: rateFmt.formatRate(1.75); checked: Math.abs(AppNarration.rate - 1.75) < 0.015; onClicked: { AppNarration.rate = 1.75; sMenu.close() } }
            MenuRow { text: rateFmt.formatRate(2.0); checked: Math.abs(AppNarration.rate - 2.0) < 0.015; onClicked: { AppNarration.rate = 2.0; sMenu.close() } }
        }
    }

    // Sleep timer popover shared by resting & expanded sleep buttons.
    component SleepMenuPopup: Popup {
        id: slMenu
        property bool sleepTimerActive: false
        property color deckMenuBg: "#1F1E1C"
        property color deckSub: "#B9B3A8"

        DeckHelpers { id: sleepFmt }

        width: 228
        padding: 6
        background: Rectangle {
            id: sleepBg
            radius: Ui.radius(10, AppTheme.radius)
            color: slMenu.deckMenuBg
            border.width: 1
            border.color: Qt.rgba(1, 1, 1, 0.12)
            Rectangle {
                z: -1
                anchors.fill: parent
                anchors.topMargin: 6
                anchors.bottomMargin: -6
                anchors.leftMargin: -3
                anchors.rightMargin: -3
                radius: sleepBg.radius > 0 ? sleepBg.radius + 2 : 0
                color: Qt.rgba(0, 0, 0, 0.32)
            }
        }
        contentItem: Column {
            spacing: 2
            Label {
                visible: slMenu.sleepTimerActive
                width: parent.width
                leftPadding: 10; rightPadding: 10; topPadding: 4; bottomPadding: 4
                text: AppNarration.sleepFading
                      ? qsTr("Fading out · %1").arg(sleepFmt.formatClock(AppNarration.sleepSecondsLeft))
                      : AppNarration.sleepSecondsLeft > 0
                        ? qsTr("Stopping in %1").arg(sleepFmt.formatClock(AppNarration.sleepSecondsLeft))
                        : qsTr("Stopping at chapter end")
                color: AppNarration.sleepFading ? AppTheme.cloudInk : slMenu.deckSub
                font.pixelSize: 11
                font.weight: Font.DemiBold
                font.features: ({ "tnum": 1 })
            }
            Rectangle { visible: slMenu.sleepTimerActive; width: parent.width; height: 1; color: Qt.rgba(1, 1, 1, 0.08) }
            MenuRow { text: qsTr("In %n minutes", "", 5); onClicked: { AppNarration.sleepIn(5); slMenu.close() } }
            MenuRow { text: qsTr("In %n minutes", "", 15); onClicked: { AppNarration.sleepIn(15); slMenu.close() } }
            MenuRow { text: qsTr("In %n minutes", "", 30); onClicked: { AppNarration.sleepIn(30); slMenu.close() } }
            MenuRow { text: qsTr("In %n minutes", "", 60); onClicked: { AppNarration.sleepIn(60); slMenu.close() } }
            MenuRow {
                text: qsTr("At the end of the chapter")
                checked: AppNarration.sleepAtChapterEnd
                onClicked: { AppNarration.sleepAtEndOfChapter(); slMenu.close() }
            }
            MenuRow {
                text: qsTr("Off")
                checked: AppNarration.sleepSecondsLeft === 0 && !AppNarration.sleepAtChapterEnd
                onClicked: { AppNarration.sleepIn(0); slMenu.close() }
            }
        }
    }
}
