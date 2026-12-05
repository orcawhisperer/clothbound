pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ClothboundCore
import "../components"

import "../components/Icons.js" as Icons
import "../components/Ui.js" as Ui

// Adaptive slim floating narration pill: always-dark warm translucent charcoal
// so it stays calm and legible over Paper, Sepia, Dusk, Night, or Omarchy
// pages. Rests as a compact 44 px single-row capsule with a 2 px hairline
// progress bar hugging its bottom inner edge, and expands smoothly on hover,
// open popover, scrubber drag, keyboard focus, or status banner to reveal full
// precision transport, sleep timer, background listen, and chapter scrubber.
Rectangle {
    id: bar

    property var look
    property var hostWindow: null
    property var toastHost: null
    // Omitted inside the open reader to avoid repeating the cover and title;
    // set true when rendered outside an open book (e.g. Library background listen).
    property bool showBookInfo: false
    // Available horizontal width between open side panels (bound by EpubReader).
    property real availableWidth: bar.parent ? bar.parent.width : 1280
    // Pause width animation while a docked side panel is actively being resized.
    property bool animateSize: true

    readonly property bool menuOpen: sleepMenu.opened || speedMenu.opened
    readonly property bool sleepTimerActive: AppNarration.sleepSecondsLeft > 0 || AppNarration.sleepAtChapterEnd
    readonly property bool hasStatusBanner: AppNarration.problem !== "" || AppNarration.preparing
                                          || AppNarration.fallbackNotice !== "" || AppNarration.fallbackVoice !== ""
                                          || AppNarration.offerOfflineSetup

    // Hover-exit debounce state so moving the pointer briefly never jitter-collapses.
    property bool hoverExpanded: false
    readonly property bool activeInteraction: pillHover.hovered || bar.menuOpen || timelineRow.dragging
                                            || pillFocusScope.activeFocus || bar.hasStatusBanner
    readonly property bool expanded: bar.activeInteraction || bar.hoverExpanded

    signal voiceRequested()
    signal followRequested()
    signal openBookRequested()
    signal listenInBackgroundRequested()

    ListenBarControls.DeckHelpers { id: fmt }

    // Always-dark warm charcoal palette.
    readonly property color deckBg: Qt.rgba(28 / 255, 27 / 255, 25 / 255, 0.94)
    readonly property color deckFg: "#F2EFE9"
    readonly property color deckSub: "#B9B3A8"
    readonly property color deckSoft: "#CFC9BE"
    readonly property color deckMuted: "#A9A296"
    readonly property color deckRim: (bar.look && bar.look.dark) ? Qt.rgba(1, 1, 1, 0.14) : Qt.rgba(0, 0, 0, 0.25)
    readonly property color deckFill: Qt.rgba(1, 1, 1, 0.08)
    readonly property color deckHover: Qt.rgba(1, 1, 1, 0.14)
    readonly property color deckPressed: Qt.rgba(1, 1, 1, 0.20)
    readonly property color deckMenuBg: "#1F1E1C"

    readonly property bool voiceIsBuiltin: String(AppNarration.voice || "").startsWith("builtin:")
    readonly property bool voiceIsStudio: String(AppNarration.voice || "").startsWith("studio:")
    readonly property bool voiceIsLocal: bar.voiceIsBuiltin || (bar.voiceIsStudio && AppAi.localIsLoopback)
    readonly property color provenanceDotColor: bar.voiceIsLocal ? AppTheme.positive
                                              : bar.voiceIsStudio ? bar.deckSoft
                                              : AppTheme.cloud
    readonly property string voiceAccent: {
        if (AppNarration.voiceAccent !== "")
            return AppNarration.voiceAccent
        if (AppVoices.count >= 0 && AppNarration.voice !== "") {
            const v = AppVoices.voice(AppNarration.voice)
            if (v && v.accent)
                return String(v.accent)
        }
        return ""
    }
    readonly property string provenanceLabel: bar.voiceIsLocal ? qsTr("On this computer")
                                            : bar.voiceIsStudio ? qsTr("Your server")
                                            : qsTr("Sent to %1").arg(AppAi.providerName)
    readonly property string voiceAccessibleName: AppNarration.voiceName
                                                + (bar.voiceAccent !== "" ? ", " + bar.voiceAccent : "")
                                                + ", " + bar.provenanceLabel
    readonly property string voiceTipText: qsTr("Choose a narrator (V)") + " · " + bar.provenanceLabel
    readonly property string sleepTipText: AppNarration.sleepFading
                                         ? qsTr("Fading out… %1").arg(fmt.formatClock(AppNarration.sleepSecondsLeft))
                                         : AppNarration.sleepSecondsLeft > 0
                                           ? qsTr("Stopping in %1").arg(fmt.formatClock(AppNarration.sleepSecondsLeft))
                                           : AppNarration.sleepAtChapterEnd ? qsTr("Sleep timer: end of chapter")
                                           : qsTr("Sleep timer")

    readonly property real rateSafe: Math.max(0.5, AppNarration.rate)
    readonly property real totalSec: AppNarration.durationUs > 0 ? (AppNarration.durationUs / 1000000.0) / bar.rateSafe : 0
    readonly property real elapsedSec: AppNarration.positionUs > 0 ? (AppNarration.positionUs / 1000000.0) / bar.rateSafe : 0
    readonly property real playbackFrac: AppNarration.durationUs > 0
                                       ? Math.max(0, Math.min(1, AppNarration.positionUs / AppNarration.durationUs)) : 0

    // Curved ±15s skip glyphs on a 24 × 24 grid (matching Icons.js line style).
    readonly property string skipBack15Path: "M11.2 3.2 L8.6 5.5 L11.2 7.8 M9.2 5.5 H12 A7.5 7.5 0 1 1 5.5 9.25"
    readonly property string skipFwd15Path: "M12.8 3.2 L15.4 5.5 L12.8 7.8 M14.8 5.5 H12 A7.5 7.5 0 1 0 18.5 9.25"

    function formatClock(secs: real): string { return fmt.formatClock(secs) }
    function formatRate(rate: real): string { return fmt.formatRate(rate) }

    onActiveInteractionChanged: {
        if (bar.activeInteraction) {
            collapseTimer.stop()
            bar.hoverExpanded = true
        } else if (bar.hoverExpanded) {
            collapseTimer.restart()
        }
    }

    // Preserve keyboard focus smoothly when Tabbing into the resting pill expands it.
    onExpandedChanged: {
        if (bar.expanded) {
            if (restPlayBtn.activeFocus)
                playBtn.forceActiveFocus()
            else if (restVoiceBtn.activeFocus)
                voiceButton.forceActiveFocus()
            else if (restFollowBtn.activeFocus && expFollowBtn.visible)
                expFollowBtn.forceActiveFocus()
            else if (restSleepBtn.activeFocus)
                sleepButton.forceActiveFocus()
            else if (restRateBtn.activeFocus)
                rateButton.forceActiveFocus()
            else if (restStopBtn.activeFocus)
                stopBtn.forceActiveFocus()
        }
    }

    onVisibleChanged: {
        if (!bar.visible) {
            collapseTimer.stop()
            bar.hoverExpanded = false
            speedMenu.close()
            sleepMenu.close()
            timelineRow.cancelDrag()
        }
    }

    Timer {
        id: collapseTimer
        interval: 450
        onTriggered: {
            if (!bar.activeInteraction)
                bar.hoverExpanded = false
        }
    }

    // Keep child controls (BusyIndicator, Popup, MenuRow, ToolTip) dark-native.
    palette.window: bar.deckMenuBg
    palette.windowText: bar.deckFg
    palette.base: bar.deckFill
    palette.alternateBase: bar.deckHover
    palette.text: bar.deckFg
    palette.button: bar.deckFill
    palette.buttonText: bar.deckFg
    palette.mid: bar.deckSub
    palette.midlight: Qt.rgba(1, 1, 1, 0.08)
    palette.dark: Qt.rgba(1, 1, 1, 0.14)
    palette.light: bar.deckMenuBg
    palette.highlight: AppTheme.accent
    palette.highlightedText: AppTheme.accentOn
    palette.link: AppTheme.accent
    palette.linkVisited: AppTheme.accentSoft
    palette.toolTipBase: bar.deckMenuBg
    palette.toolTipText: bar.deckFg

    readonly property real maxBarWidth: Math.max(300, bar.availableWidth - 24)
    readonly property real restingTargetWidth: {
        let w = 368
        if (!AppNarration.following)
            w += 44
        if (bar.sleepTimerActive)
            w += 46
        if (bar.showBookInfo)
            w += 40
        return Math.min(420, w)
    }
    readonly property real expandedTargetWidth: (bar.sleepTimerActive || bar.showBookInfo) ? 568
                                              : !AppNarration.following ? 556 : 544
    readonly property real expandedTargetHeight: bar.hasStatusBanner ? (86 + 6 + Math.max(24, statusBannerRow.implicitHeight)) : 86

    width: Math.min(bar.maxBarWidth, bar.expanded ? bar.expandedTargetWidth : bar.restingTargetWidth)
    height: bar.expanded ? bar.expandedTargetHeight : 44
    radius: Ui.radius(bar.expanded ? 16 : 22, AppTheme.radius)

    Behavior on width {
        enabled: !AppTheme.reducedMotion && bar.animateSize
        NumberAnimation { duration: 220; easing.type: Easing.OutCubic }
    }
    Behavior on height {
        enabled: !AppTheme.reducedMotion
        NumberAnimation { duration: 220; easing.type: Easing.OutCubic }
    }
    Behavior on radius {
        enabled: !AppTheme.reducedMotion
        NumberAnimation { duration: 220; easing.type: Easing.OutCubic }
    }

    color: bar.deckBg
    border.width: 1
    border.color: bar.deckRim
    Accessible.role: Accessible.Pane
    Accessible.name: qsTr("Now playing")

    // Soft layered shadow so the dark pill floats calmly above the page.
    Rectangle {
        z: -2; anchors.fill: parent; anchors.topMargin: 10; anchors.bottomMargin: -8
        anchors.leftMargin: -3; anchors.rightMargin: -3
        radius: bar.radius > 0 ? bar.radius + 3 : 0
        color: Qt.rgba(40 / 255, 30 / 255, 10 / 255, 0.22)
    }
    Rectangle {
        z: -1; anchors.fill: parent; anchors.topMargin: 4; anchors.bottomMargin: -4
        radius: bar.radius
        color: Qt.rgba(0, 0, 0, 0.28)
    }

    // Subtle inner rim highlight for glass-pill depth.
    Rectangle {
        z: 0; anchors.fill: parent; anchors.margins: 1
        radius: bar.radius > 0 ? Math.max(0, bar.radius - 1) : 0
        color: "transparent"; border.width: 1; border.color: Qt.rgba(1, 1, 1, 0.05)
    }

    HoverHandler { id: pillHover }

    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.AllButtons
        onWheel: (wheel) => wheel.accepted = true
    }

    FocusScope {
        id: pillFocusScope
        anchors.fill: parent

        Item {
            id: contentClip
            anchors.fill: parent
            clip: true

            // =========================================================================
            // RESTING STATE: 44 px single-row calm capsule + 2 px bottom hairline
            // =========================================================================
            Item {
                id: restingLayer
                anchors.left: parent.left; anchors.right: parent.right; anchors.bottom: parent.bottom
                height: 44
                opacity: bar.expanded ? 0 : 1
                Behavior on opacity {
                    enabled: !AppTheme.reducedMotion
                    NumberAnimation { duration: bar.expanded ? 110 : 170; easing.type: Easing.OutCubic }
                }
                visible: restingLayer.opacity > 0.01
                enabled: !bar.expanded

                RowLayout {
                    anchors.fill: parent; anchors.leftMargin: 6; anchors.rightMargin: 7; spacing: 6

                    ListenBarControls.CoverThumbButton {
                        id: restCoverBtn
                        visible: bar.showBookInfo
                        Layout.preferredWidth: 22; Layout.preferredHeight: 30; Layout.leftMargin: 2; Layout.alignment: Qt.AlignVCenter
                        coverMargin: 1; showTip: !bar.expanded
                        onClicked: bar.openBookRequested()
                    }

                    ListenBarControls.PlayButton {
                        id: restPlayBtn
                        Layout.preferredWidth: 32; Layout.preferredHeight: 32; Layout.alignment: Qt.AlignVCenter
                        buttonSize: 32; glyphSize: 14; spinnerSize: 18; focusMargin: -2
                        focusRingColor: bar.deckFg; showTip: !bar.expanded
                    }

                    ListenBarControls.VoiceChipButton {
                        id: restVoiceBtn
                        Layout.fillWidth: true; Layout.minimumWidth: 64; Layout.preferredHeight: 28; Layout.alignment: Qt.AlignVCenter
                        labelText: bar.showBookInfo && AppReader.title !== ""
                                   ? (AppReader.title + (AppNarration.voiceName !== "" ? " · " + AppNarration.voiceName : ""))
                                   : AppNarration.voiceName
                        accessibleLabel: bar.voiceAccessibleName
                        tipText: bar.voiceTipText
                        dotColor: bar.provenanceDotColor
                        fgColor: bar.deckFg; softColor: bar.deckSoft; mutedColor: bar.deckMuted
                        fillColor: bar.deckFill; hoverColor: bar.deckHover
                        pillRadius: 14; itemSpacing: 6; naturalPad: 12; showTip: !bar.expanded
                        onClicked: { speedMenu.close(); sleepMenu.close(); bar.voiceRequested() }
                    }

                    ListenBarControls.FollowChipButton {
                        id: restFollowBtn
                        visible: !AppNarration.following
                        Layout.alignment: Qt.AlignVCenter
                        chipHeight: 26; glyphSize: 11; hPad: 14; fgColor: bar.deckFg; showTip: !bar.expanded
                        onClicked: bar.followRequested()
                    }

                    AbstractButton {
                        id: restSleepBtn
                        visible: bar.sleepTimerActive
                        Layout.preferredHeight: 26
                        Layout.preferredWidth: Math.max(54, restSleepRow.implicitWidth + 12)
                        Layout.alignment: Qt.AlignVCenter
                        hoverEnabled: true; focusPolicy: Qt.TabFocus
                        Accessible.role: Accessible.Button
                        Accessible.name: bar.sleepTipText
                        onClicked: { speedMenu.close(); sleepMenu.opened ? sleepMenu.close() : sleepMenu.open() }
                        background: Rectangle {
                            radius: Ui.radius(13, AppTheme.radius)
                            color: AppNarration.sleepFading ? AppTheme.cloudSoft
                                 : restSleepBtn.hovered ? bar.deckHover : bar.deckFill
                            border.width: AppNarration.sleepFading ? 1 : 0
                            border.color: Ui.tint(AppTheme.cloud, 0.40)
                        }
                        contentItem: Item {
                            Row {
                                id: restSleepRow; anchors.centerIn: parent; spacing: 4
                                Glyph { anchors.verticalCenter: parent.verticalCenter; width: 12; height: 12; path: Icons.moon; color: AppNarration.sleepFading ? AppTheme.cloudInk : AppTheme.accent }
                                Label {
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: AppNarration.sleepSecondsLeft > 0 ? bar.formatClock(AppNarration.sleepSecondsLeft) : qsTr("Chapter")
                                    color: AppNarration.sleepFading ? AppTheme.cloudInk : bar.deckSoft
                                    font.pixelSize: 11; font.weight: Font.DemiBold; font.features: ({ "tnum": 1 })
                                }
                            }
                        }
                        HoverHandler { cursorShape: Qt.PointingHandCursor }
                    }

                    ListenBarControls.RateChipButton {
                        id: restRateBtn
                        Layout.alignment: Qt.AlignVCenter
                        rateText: bar.formatRate(AppNarration.rate)
                        menuOpened: speedMenu.opened; showTip: !bar.expanded
                        pillRadius: 13; pillHeight: 26; fgColor: bar.deckFg
                        idleFill: bar.deckFill; hoverFill: bar.deckHover; pressedFill: bar.deckPressed
                        onClicked: { sleepMenu.close(); speedMenu.opened ? speedMenu.close() : speedMenu.open() }
                    }

                    ListenBarControls.DeckIconButton {
                        id: restStopBtn
                        Layout.alignment: Qt.AlignVCenter
                        iconPath: Icons.close; iconSize: 13; iconStroke: 2.0; roundRadius: true
                        accessibleLabel: qsTr("Stop listening"); tipText: qsTr("Stop listening (⇧P)"); showTip: !bar.expanded
                        fgColor: bar.deckFg; idleColor: bar.deckSub; fillColor: bar.deckFill; pressedColor: bar.deckPressed
                        onClicked: AppNarration.stop()
                    }
                }

                Rectangle {
                    id: restingHairline
                    anchors.bottom: parent.bottom; anchors.bottomMargin: 1
                    anchors.left: parent.left; anchors.right: parent.right
                    anchors.leftMargin: bar.radius > 0 ? Math.max(14, bar.radius - 2) : 1
                    anchors.rightMargin: bar.radius > 0 ? Math.max(14, bar.radius - 2) : 1
                    height: 2; radius: bar.radius > 0 ? 1 : 0; color: Qt.rgba(1, 1, 1, 0.10)
                    Accessible.role: Accessible.ProgressBar
                    Accessible.name: qsTr("Chapter progress")

                    Rectangle {
                        id: restingHairlineFill
                        anchors.left: parent.left; anchors.top: parent.top; anchors.bottom: parent.bottom
                        readonly property real frac: AppNarration.sleepFading
                            ? Math.max(0, Math.min(1, AppNarration.sleepSecondsLeft / 10.0))
                            : bar.playbackFrac
                        width: restingHairline.width * restingHairlineFill.frac
                        radius: restingHairline.radius
                        color: AppNarration.sleepFading ? AppTheme.cloud : AppTheme.accent
                        Behavior on width { enabled: !AppTheme.reducedMotion; NumberAnimation { duration: 150; easing.type: Easing.OutCubic } }
                        Behavior on color { enabled: !AppTheme.reducedMotion; ColorAnimation { duration: 180 } }
                    }
                }
            }

            // =========================================================================
            // EXPANDED STATE: Precision transport + secondary controls + scrubber
            // =========================================================================
            ColumnLayout {
                id: expandedCol
                anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top
                anchors.topMargin: 10; anchors.leftMargin: 12; anchors.rightMargin: 12; spacing: 8
                opacity: bar.expanded ? 1 : 0
                Behavior on opacity {
                    enabled: !AppTheme.reducedMotion
                    NumberAnimation { duration: bar.expanded ? 180 : 110; easing.type: Easing.OutCubic }
                }
                visible: expandedCol.opacity > 0.01
                enabled: bar.expanded

                Item {
                    id: expandedRow1
                    Layout.fillWidth: true; Layout.preferredHeight: 36

                    RowLayout {
                        id: expandedLeftZone
                        anchors.left: parent.left; anchors.right: transportRow.left; anchors.rightMargin: 8
                        anchors.verticalCenter: parent.verticalCenter; height: parent.height; spacing: 6; clip: true

                        ListenBarControls.CoverThumbButton {
                            id: expCoverBtn
                            visible: bar.showBookInfo
                            Layout.preferredWidth: 24; Layout.preferredHeight: 34; Layout.alignment: Qt.AlignVCenter
                            showSpineShadow: true
                            onClicked: bar.openBookRequested()
                        }

                        ColumnLayout {
                            Layout.fillWidth: true; Layout.minimumWidth: 0; Layout.alignment: Qt.AlignVCenter; spacing: 1

                            AbstractButton {
                                id: bookTitleBtn
                                visible: bar.showBookInfo && AppReader.title !== ""
                                Layout.fillWidth: true; Layout.minimumWidth: 40; implicitHeight: 16
                                hoverEnabled: true; focusPolicy: Qt.TabFocus
                                Accessible.role: Accessible.Button
                                Accessible.name: qsTr("Back to the book")
                                onClicked: bar.openBookRequested()
                                background: Rectangle {
                                    radius: Ui.radius(4, AppTheme.radius)
                                    color: bookTitleBtn.pressed ? bar.deckHover : bookTitleBtn.hovered ? bar.deckFill : "transparent"
                                }
                                contentItem: Label {
                                    leftPadding: 4; rightPadding: 4; verticalAlignment: Text.AlignVCenter
                                    text: AppReader.title
                                    color: bookTitleBtn.hovered ? AppTheme.accent : bar.deckFg
                                    font.pixelSize: 12; font.weight: Font.DemiBold; elide: Text.ElideRight
                                }
                                HoverHandler { cursorShape: Qt.PointingHandCursor }
                                ToolTip.visible: bookTitleBtn.hovered; ToolTip.text: qsTr("Back to the book"); ToolTip.delay: 500
                            }

                            ListenBarControls.VoiceChipButton {
                                id: voiceButton
                                Layout.fillWidth: true; Layout.minimumWidth: 44
                                implicitHeight: bar.showBookInfo ? 18 : 28
                                labelText: AppNarration.voiceName
                                accessibleLabel: bar.voiceAccessibleName
                                tipText: bar.voiceTipText
                                dotColor: bar.provenanceDotColor
                                fgColor: bar.deckFg; softColor: bar.deckSoft; mutedColor: bar.deckMuted
                                fillColor: bar.deckFill; hoverColor: bar.deckHover
                                labelPixelSize: bar.showBookInfo ? 11 : 12
                                pillRadius: 8; itemSpacing: 5; naturalPad: 8
                                onClicked: { speedMenu.close(); sleepMenu.close(); bar.voiceRequested() }
                            }
                        }

                        ListenBarControls.FollowChipButton {
                            id: expFollowBtn
                            visible: !AppNarration.following
                            Layout.alignment: Qt.AlignVCenter
                            chipHeight: 24; glyphSize: 10; hPad: 12; fgColor: bar.deckFg
                            onClicked: bar.followRequested()
                        }
                    }

                    Row {
                        id: transportRow
                        anchors.centerIn: parent; spacing: 3

                        ListenBarControls.DeckIconButton {
                            id: prevBtn; anchors.verticalCenter: parent.verticalCenter
                            iconPath: Icons.skipBackSolid; iconFilled: true; iconSize: 15; roundRadius: true
                            accessibleLabel: qsTr("Previous sentence"); tipText: qsTr("Previous sentence")
                            fgColor: bar.deckFg; idleColor: bar.deckSoft; fillColor: bar.deckFill; pressedColor: bar.deckPressed
                            onClicked: AppNarration.prevSentence()
                        }
                        ListenBarControls.Skip15Button {
                            id: back15Btn; visible: bar.width >= 470; anchors.verticalCenter: parent.verticalCenter
                            iconPath: bar.skipBack15Path
                            accessibleLabel: qsTr("Back 15 seconds"); tipText: qsTr("Back 15 seconds (⇧←)")
                            fgColor: bar.deckFg; subColor: bar.deckSub; fillColor: bar.deckFill; pressedColor: bar.deckPressed
                            onClicked: AppNarration.skipSeconds(-15)
                        }
                        ListenBarControls.PlayButton {
                            id: playBtn; anchors.verticalCenter: parent.verticalCenter
                            buttonSize: 36; glyphSize: 15; spinnerSize: 20; focusMargin: -3; focusRingColor: bar.deckFg
                        }
                        ListenBarControls.Skip15Button {
                            id: fwd15Btn; visible: bar.width >= 470; anchors.verticalCenter: parent.verticalCenter
                            iconPath: bar.skipFwd15Path
                            accessibleLabel: qsTr("Forward 15 seconds"); tipText: qsTr("Forward 15 seconds (⇧→)")
                            fgColor: bar.deckFg; subColor: bar.deckSub; fillColor: bar.deckFill; pressedColor: bar.deckPressed
                            onClicked: AppNarration.skipSeconds(15)
                        }
                        ListenBarControls.DeckIconButton {
                            id: nextBtn; anchors.verticalCenter: parent.verticalCenter
                            iconPath: Icons.skipForwardSolid; iconFilled: true; iconSize: 15; roundRadius: true
                            accessibleLabel: qsTr("Next sentence"); tipText: qsTr("Next sentence")
                            fgColor: bar.deckFg; idleColor: bar.deckSoft; fillColor: bar.deckFill; pressedColor: bar.deckPressed
                            onClicked: AppNarration.nextSentence()
                        }
                    }

                    Row {
                        id: rightRow
                        anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter; spacing: 3

                        ListenBarControls.RateChipButton {
                            id: rateButton; anchors.verticalCenter: parent.verticalCenter
                            rateText: bar.formatRate(AppNarration.rate)
                            menuOpened: speedMenu.opened; pillRadius: 7; pillHeight: 28; borderedWhenOpen: true
                            fgColor: bar.deckFg; idleFill: Qt.rgba(1, 1, 1, 0.07); hoverFill: bar.deckHover; pressedFill: bar.deckPressed
                            onClicked: { sleepMenu.close(); speedMenu.opened ? speedMenu.close() : speedMenu.open() }
                        }

                        AbstractButton {
                            id: sleepButton
                            anchors.verticalCenter: parent.verticalCenter
                            readonly property bool timerActive: bar.sleepTimerActive
                            implicitHeight: 28
                            implicitWidth: sleepButton.timerActive ? Math.max(62, sleepRow.implicitWidth + 14) : 28
                            hoverEnabled: true; focusPolicy: Qt.TabFocus
                            Accessible.role: Accessible.Button
                            Accessible.name: bar.sleepTipText
                            background: Rectangle {
                                radius: Ui.radius(7, AppTheme.radius); clip: true
                                color: AppNarration.sleepFading ? AppTheme.cloudSoft
                                     : sleepMenu.opened ? bar.deckHover
                                     : sleepButton.pressed ? bar.deckPressed
                                     : sleepButton.hovered ? bar.deckFill : "transparent"
                                border.width: AppNarration.sleepFading ? 1 : 0
                                border.color: Ui.tint(AppTheme.cloud, 0.40)

                                Rectangle {
                                    visible: AppNarration.sleepFading
                                    anchors.left: parent.left; anchors.bottom: parent.bottom; height: 2
                                    width: parent.width * Math.max(0, Math.min(1, AppNarration.sleepSecondsLeft / 10.0))
                                    color: AppTheme.cloud
                                    Behavior on width { enabled: !AppTheme.reducedMotion; NumberAnimation { duration: 150 } }
                                }
                                Rectangle {
                                    anchors.fill: parent; anchors.margins: -2; visible: sleepButton.visualFocus
                                    radius: Ui.radius(9, AppTheme.radius); color: "transparent"; border.width: 2; border.color: AppTheme.accent
                                }
                            }
                            contentItem: Item {
                                Row {
                                    id: sleepRow; anchors.centerIn: parent; spacing: 4
                                    Glyph {
                                        id: sleepMoon; anchors.verticalCenter: parent.verticalCenter
                                        width: 14; height: 14; path: Icons.moon
                                        color: AppNarration.sleepFading ? AppTheme.cloudInk
                                             : sleepButton.timerActive ? AppTheme.accent : bar.deckSoft
                                        SequentialAnimation on opacity {
                                            id: sleepPulseAnim
                                            running: AppNarration.sleepFading && expandedCol.visible && !AppTheme.reducedMotion
                                            loops: Animation.Infinite
                                            NumberAnimation { to: 0.45; duration: 600; easing.type: Easing.InOutSine }
                                            NumberAnimation { to: 1.0; duration: 600; easing.type: Easing.InOutSine }
                                            onRunningChanged: if (!sleepPulseAnim.running) sleepMoon.opacity = 1.0
                                        }
                                    }
                                    Label {
                                        anchors.verticalCenter: parent.verticalCenter
                                        visible: sleepButton.timerActive
                                        text: AppNarration.sleepSecondsLeft > 0 ? bar.formatClock(AppNarration.sleepSecondsLeft) : qsTr("Chapter")
                                        color: AppNarration.sleepFading ? AppTheme.cloudInk : bar.deckSoft
                                        font.pixelSize: 12; font.weight: AppNarration.sleepSecondsLeft > 0 ? Font.DemiBold : Font.Normal
                                        font.features: ({ "tnum": 1 })
                                    }
                                }
                            }
                            onClicked: { speedMenu.close(); sleepMenu.opened ? sleepMenu.close() : sleepMenu.open() }
                            HoverHandler { cursorShape: Qt.PointingHandCursor }
                            ToolTip.visible: sleepButton.hovered && !sleepMenu.opened
                            ToolTip.text: bar.sleepTipText
                            ToolTip.delay: 600
                        }

                        ListenBarControls.DeckIconButton {
                            id: trayBtn; visible: bar.width >= 420; anchors.verticalCenter: parent.verticalCenter
                            iconPath: Icons.tray; iconSize: 14
                            accessibleLabel: qsTr("Keep listening in the background")
                            tipText: qsTr("Keep listening in the background")
                            fgColor: bar.deckFg; idleColor: bar.deckSoft; fillColor: bar.deckFill; pressedColor: bar.deckPressed
                            onClicked: bar.listenInBackgroundRequested()
                        }

                        ListenBarControls.DeckIconButton {
                            id: stopBtn; anchors.verticalCenter: parent.verticalCenter
                            iconPath: Icons.close; iconSize: 13; iconStroke: 2.0
                            accessibleLabel: qsTr("Stop listening"); tipText: qsTr("Stop listening (⇧P)")
                            fgColor: bar.deckFg; idleColor: bar.deckSoft; fillColor: bar.deckFill; pressedColor: bar.deckPressed
                            onClicked: AppNarration.stop()
                        }
                    }
                }

                ListenBarControls.ChapterTimeline {
                    id: timelineRow
                    Layout.fillWidth: true; Layout.preferredHeight: 22; Layout.leftMargin: 2; Layout.rightMargin: 2
                    barWidth: bar.width; totalSec: bar.totalSec; elapsedSec: bar.elapsedSec; playbackFrac: bar.playbackFrac
                    deckFg: bar.deckFg; deckMuted: bar.deckMuted
                }

                RowLayout {
                    id: statusBannerRow
                    visible: bar.hasStatusBanner
                    Layout.fillWidth: true; Layout.leftMargin: 2; Layout.rightMargin: 2; spacing: 8
                    Label {
                        Layout.fillWidth: true
                        text: AppNarration.problem !== "" ? AppNarration.problem
                            : AppNarration.preparing ? qsTr("Preparing ahead · %1%").arg(AppNarration.preparedPercent)
                            : AppNarration.fallbackNotice
                        color: AppNarration.problem !== "" ? AppTheme.cloudInk : bar.deckSub
                        font.pixelSize: 12; elide: Text.ElideRight
                    }
                    TextButton {
                        visible: AppNarration.fallbackVoice !== ""
                        size: "compact"; text: qsTr("Use %1 offline").arg(AppNarration.fallbackVoiceName)
                        Accessible.role: Accessible.Button; Accessible.name: text
                        onClicked: AppNarration.useFallbackVoice()
                    }
                    TextButton {
                        visible: AppNarration.fallbackVoice === "" && AppNarration.offerOfflineSetup
                        size: "compact"; text: qsTr("Offline voices")
                        Accessible.role: Accessible.Button; Accessible.name: text
                        onClicked: bar.voiceRequested()
                    }
                }
            }
        }
    }

    // Live floating scrub timestamp pill while dragging (outside contentClip so never clipped).
    Rectangle {
        id: scrubTip
        visible: timelineRow.dragging && bar.totalSec > 0 && bar.expanded
        z: 20
        readonly property real knobX: 14 + timelineRow.scrubberX + timelineRow.scrubberWidth * timelineRow.displayFrac
        x: Math.max(8, Math.min(bar.width - scrubTip.width - 8, scrubTip.knobX - scrubTip.width / 2))
        y: 10 + expandedRow1.height + 8 - scrubTip.height - 6
        width: scrubTipLabel.implicitWidth + 12; height: 22
        radius: Ui.radius(6, AppTheme.radius); color: bar.deckMenuBg
        border.width: 1; border.color: Qt.rgba(1, 1, 1, 0.14)
        Label {
            id: scrubTipLabel; anchors.centerIn: parent
            text: bar.formatClock(timelineRow.shownElapsed)
            color: bar.deckFg; font.pixelSize: 11; font.weight: Font.DemiBold; font.features: ({ "tnum": 1 })
        }
    }

    ListenBarControls.SpeedMenuPopup {
        id: speedMenu
        y: -speedMenu.height - 10
        readonly property real anchorX: (bar.width - 12) - rightRow.implicitWidth + rateButton.x + rateButton.width / 2
        x: Math.max(0, Math.min(bar.width - speedMenu.width, speedMenu.anchorX - speedMenu.width / 2))
        deckMenuBg: bar.deckMenuBg; deckFg: bar.deckFg
        deckFill: bar.deckFill; deckHover: bar.deckHover; deckPressed: bar.deckPressed
    }

    ListenBarControls.SleepMenuPopup {
        id: sleepMenu
        y: -sleepMenu.height - 10
        readonly property real anchorX: (bar.width - 12) - rightRow.implicitWidth + sleepButton.x + sleepButton.width / 2
        x: Math.max(0, Math.min(bar.width - sleepMenu.width, sleepMenu.anchorX - sleepMenu.width / 2))
        sleepTimerActive: bar.sleepTimerActive
        deckMenuBg: bar.deckMenuBg; deckSub: bar.deckSub
    }
}
