pragma ComponentBehavior: Bound

import ClothboundCore
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../components"

import "../components/Format.js" as Format
import "../components/Icons.js" as Icons
import "../components/Ui.js" as Ui

// Reading Stats & Insights modal sheet for LibraryView.
FocusScope {
    id: sheet

    property bool open: false
    property int statsRevision: 0

    readonly property var stats: sheet.open && sheet.statsRevision >= 0 ? AppLibrary.readingStats : ({})
    readonly property real maxDaySeconds: {
        const days = sheet.stats.recentDays || []
        let m = 60
        for (let i = 0; i < days.length; ++i)
            if ((days[i].seconds || 0) > m)
                m = days[i].seconds
        return m
    }

    signal closed()

    function formatDurationSeconds(seconds) {
        if (!seconds || seconds <= 0)
            return qsTr("0 min")
        const mins = Math.round(seconds / 60)
        if (mins < 1)
            return qsTr("Under 1 min")
        return Format.duration(mins)
    }

    function show() {
        sheet.open = true
        sheet.forceActiveFocus()
    }
    function close() {
        if (!sheet.open)
            return
        sheet.open = false
        sheet.closed()
    }

    anchors.fill: parent
    visible: sheet.open
    Accessible.role: Accessible.Dialog
    Accessible.name: qsTr("Reading stats")
    Keys.onEscapePressed: sheet.close()

    Rectangle {
        anchors.fill: parent
        color: AppTheme.scrim
        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.AllButtons
            onPressed: sheet.close()
            onWheel: (wheel) => wheel.accepted = true
        }
    }

    Rectangle {
        anchors.centerIn: parent
        width: Math.min(sheet.width - 48, 580)
        height: Math.min(sheet.height - 64, statsCol.implicitHeight + 48)
        radius: Ui.radius(14, AppTheme.radius)
        color: AppTheme.raised
        border.color: Ui.tint(AppTheme.ink1, 0.10)

        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.AllButtons
            onWheel: (wheel) => wheel.accepted = true
        }

        ColumnLayout {
            id: statsCol
            anchors.fill: parent
            anchors.margins: 24
            spacing: 16

            RowLayout {
                Layout.fillWidth: true
                Glyph { Layout.preferredWidth: 20; Layout.preferredHeight: 20; path: Icons.stats; color: AppTheme.accentInk }
                Label {
                    Layout.fillWidth: true
                    text: qsTr("Reading stats")
                    color: AppTheme.ink1
                    font.family: "Literata"
                    font.pixelSize: 20
                    font.weight: Font.Medium
                }
                IconButton {
                    glyph: Icons.close
                    tip: qsTr("Close (Esc)")
                    onClicked: sheet.close()
                }
            }

            // 4 KPI Cards
            GridLayout {
                Layout.fillWidth: true
                columns: 2
                columnSpacing: 10
                rowSpacing: 10

                component StatTile: Rectangle {
                    id: tile
                    property string label
                    property string value
                    property string detail
                    Layout.fillWidth: true
                    Layout.preferredHeight: 82
                    radius: Ui.radius(10, AppTheme.radius)
                    color: Ui.tint(AppTheme.ink1, 0.04)
                    border.color: Ui.tint(AppTheme.ink1, 0.07)
                    Accessible.role: Accessible.StaticText
                    Accessible.name: tile.label + ": " + tile.value + (tile.detail !== "" ? ", " + tile.detail : "")

                    ColumnLayout {
                        anchors.fill: parent
                        anchors.margins: 14
                        spacing: 2
                        Label {
                            text: tile.label
                            color: AppTheme.ink3
                            font.pixelSize: 12
                        }
                        Label {
                            text: tile.value
                            color: AppTheme.ink1
                            font.family: "Literata"
                            font.pixelSize: 21
                            font.weight: Font.Medium
                            font.features: ({ "tnum": 1 })
                        }
                        Label {
                            visible: text !== ""
                            text: tile.detail
                            color: AppTheme.ink3
                            font.pixelSize: 11
                            font.features: ({ "tnum": 1 })
                        }
                    }
                }

                StatTile {
                    label: qsTr("Total time read")
                    value: sheet.formatDurationSeconds(sheet.stats.totalSeconds || 0)
                    detail: qsTr("Today: %1 · Week: %2")
                        .arg(sheet.formatDurationSeconds(sheet.stats.todaySeconds || 0))
                        .arg(sheet.formatDurationSeconds(sheet.stats.weekSeconds || 0))
                }
                StatTile {
                    label: qsTr("Reading streak")
                    value: qsTr("%n days", "", sheet.stats.streakDays || 0)
                    detail: (sheet.stats.longestStreak || 0) > 0
                        ? qsTr("Longest: %1 · Active: %2")
                            .arg(qsTr("%n days", "", sheet.stats.longestStreak || 0))
                            .arg(qsTr("%n days", "", sheet.stats.activeDays || 0))
                        : qsTr("Start reading today")
                }
                StatTile {
                    label: qsTr("Books finished")
                    value: {
                        const _lang = AppTranslator.language
                        return (sheet.stats.finishedBooks || 0).toLocaleString(Qt.locale(), "f", 0)
                    }
                    detail: qsTr("%1 reading · %2 unread")
                        .arg(sheet.stats.readingBooks || 0)
                        .arg(sheet.stats.unreadBooks || 0)
                }
                StatTile {
                    label: qsTr("Reading pace")
                    value: {
                        const _lang = AppTranslator.language
                        return qsTr("%1 wpm").arg((sheet.stats.wordsPerMinute || 260).toLocaleString(Qt.locale(), "f", 0))
                    }
                    detail: qsTr("Learned from your reading")
                }
            }

            // 14-day activity chart
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 8

                Label {
                    text: qsTr("Last 14 days")
                    color: AppTheme.ink3
                    font.pixelSize: 11
                    font.weight: Font.DemiBold
                    font.letterSpacing: 0.22
                }

                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 116
                    radius: Ui.radius(10, AppTheme.radius)
                    color: Ui.tint(AppTheme.ink1, 0.03)
                    border.color: Ui.tint(AppTheme.ink1, 0.07)

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 12
                        anchors.rightMargin: 12
                        anchors.topMargin: 14
                        anchors.bottomMargin: 10
                        spacing: 6

                        Repeater {
                            model: sheet.stats.recentDays || []
                            delegate: Item {
                                id: dayBar
                                required property var modelData
                                required property int index
                                Layout.fillWidth: true
                                Layout.fillHeight: true

                                readonly property real secs: dayBar.modelData.seconds || 0
                                readonly property real ratio: dayBar.secs > 0 ? Math.max(0.08, dayBar.secs / sheet.maxDaySeconds) : 0

                                Rectangle {
                                    anchors.bottom: dayLbl.top
                                    anchors.bottomMargin: 6
                                    anchors.horizontalCenter: parent.horizontalCenter
                                    width: Math.min(20, dayBar.width - 2)
                                    height: dayBar.secs > 0 ? Math.max(5, (dayBar.height - 24) * dayBar.ratio) : 3
                                    radius: Ui.radius(3, AppTheme.radius)
                                    color: dayBar.secs > 0 ? AppTheme.accent : Ui.tint(AppTheme.ink1, 0.12)
                                    opacity: barHover.hovered ? 1.0 : (dayBar.secs > 0 ? 0.85 : 0.5)
                                }

                                Label {
                                    id: dayLbl
                                    anchors.bottom: parent.bottom
                                    anchors.horizontalCenter: parent.horizontalCenter
                                    text: (dayBar.modelData.shortLabel || "").slice(0, 2)
                                    color: dayBar.index === 13 ? AppTheme.ink1 : AppTheme.ink3
                                    font.pixelSize: 10
                                    font.weight: dayBar.index === 13 ? Font.DemiBold : Font.Normal
                                }

                                HoverHandler { id: barHover }
                                ToolTip.visible: barHover.hovered
                                ToolTip.text: dayBar.modelData.day + " · " + sheet.formatDurationSeconds(dayBar.secs)
                            }
                        }
                    }
                }
            }
        }
    }
}
