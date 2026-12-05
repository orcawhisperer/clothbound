pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ClothboundCore
import "../components"

import "../components/Icons.js" as Icons
import "../components/Ui.js" as Ui

// Monthly AI budget & usage ledger sheet (preserves $0 strict budget, No limit & ledger).
Sheet {
    id: budgetSheet

    property var toastHost: null
    property bool confirmingResetUsage: false

    parent: Overlay.overlay
    z: 80
    title: qsTr("Monthly budget")
    glyph: Icons.sparkle
    cardWidth: 460
    Accessible.role: Accessible.Dialog
    Accessible.name: qsTr("Monthly budget")

    function money(value) {
        return Number(value).toLocaleCurrencyString(Qt.locale("en_US"), "$")
    }

    onOpenChanged: {
        if (!budgetSheet.open)
            budgetSheet.confirmingResetUsage = false
    }

    Timer {
        running: budgetSheet.confirmingResetUsage
        interval: 4000
        onTriggered: budgetSheet.confirmingResetUsage = false
    }

    Flickable {
        id: budgetFlick
        width: parent.width
        implicitHeight: Math.min(budgetBody.implicitHeight,
                                 Math.max(220, (Overlay.overlay ? Overlay.overlay.height : 600) - 180))
        contentWidth: budgetFlick.width
        contentHeight: budgetBody.implicitHeight
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ScrollBar {}

        ColumnLayout {
            id: budgetBody
            width: budgetFlick.width
            spacing: 14

            RowLayout {
                Layout.fillWidth: true
                spacing: 6
                Label {
                    Layout.fillWidth: true
                    text: AppAi.unlimitedBudget
                          ? qsTr("About %1 this month · no limit").arg(budgetSheet.money(AppAi.spentThisMonth))
                          : AppAi.budget <= 0
                          ? qsTr("About %1 this month · cloud spending paused ($0)").arg(budgetSheet.money(AppAi.spentThisMonth))
                          : qsTr("About %1 of your %2 budget").arg(budgetSheet.money(AppAi.spentThisMonth)).arg(budgetSheet.money(AppAi.budget))
                    color: AppTheme.ink1
                    font.pixelSize: 13
                    font.weight: Font.Medium
                    wrapMode: Text.Wrap
                }
                IconButton {
                    tip: qsTr("Lower the budget")
                    Accessible.role: Accessible.Button
                    Accessible.name: qsTr("Lower the budget")
                    enabled: !AppAi.unlimitedBudget && AppAi.budget > 0
                    contentItem: Label {
                        text: "−"
                        color: AppTheme.ink1
                        font.pixelSize: 17
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                    onClicked: AppAi.budget = Math.max(0, AppAi.budget - (AppAi.budget > 20 ? 10 : 5))
                }
                IconButton {
                    tip: qsTr("Raise the budget")
                    Accessible.role: Accessible.Button
                    Accessible.name: qsTr("Raise the budget")
                    contentItem: Label {
                        text: "+"
                        color: AppTheme.ink1
                        font.pixelSize: 17
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                    onClicked: {
                        if (AppAi.unlimitedBudget)
                            AppAi.unlimitedBudget = false
                        AppAi.budget = AppAi.budget + (AppAi.budget >= 20 ? 10 : 5)
                    }
                }
            }

            // Quick budget presets (strictly preserves $0 vs explicit No limit).
            Flow {
                Layout.fillWidth: true
                spacing: 6
                TextButton {
                    size: "compact"
                    primary: !AppAi.unlimitedBudget && AppAi.budget <= 0
                    text: qsTr("Pause ($0)")
                    Accessible.role: Accessible.Button
                    Accessible.name: qsTr("Pause cloud spending at $0")
                    onClicked: {
                        AppAi.unlimitedBudget = false
                        AppAi.budget = 0
                    }
                }
                Repeater {
                    model: [5, 10, 25]
                    delegate: TextButton {
                        id: presetBtn
                        required property int modelData
                        size: "compact"
                        primary: !AppAi.unlimitedBudget && Math.abs(AppAi.budget - presetBtn.modelData) < 0.01
                        text: "$" + presetBtn.modelData
                        Accessible.role: Accessible.Button
                        Accessible.name: qsTr("Set monthly budget to $%1").arg(presetBtn.modelData)
                        onClicked: {
                            AppAi.unlimitedBudget = false
                            AppAi.budget = presetBtn.modelData
                        }
                    }
                }
                TextButton {
                    size: "compact"
                    primary: AppAi.unlimitedBudget
                    text: qsTr("No limit")
                    Accessible.role: Accessible.Button
                    Accessible.name: qsTr("No monthly budget limit")
                    onClicked: AppAi.unlimitedBudget = !AppAi.unlimitedBudget
                }
            }

            Rectangle {
                id: progressTrack
                Layout.fillWidth: true
                Layout.preferredHeight: 6
                radius: 3
                visible: !AppAi.unlimitedBudget
                color: Ui.tint(AppTheme.ink1, 0.08)
                Accessible.role: Accessible.ProgressBar
                Accessible.name: qsTr("Monthly budget usage")
                Rectangle {
                    width: progressTrack.width * Math.min(1, AppAi.budget > 0 ? AppAi.spentThisMonth / AppAi.budget : (AppAi.spentThisMonth > 0 ? 1 : 0))
                    height: progressTrack.height
                    radius: 3
                    color: AppAi.budget > 0 && AppAi.spentThisMonth >= AppAi.budget ? AppTheme.danger
                         : AppAi.budget <= 0 || AppAi.spentThisMonth > AppAi.budget * 0.8 ? AppTheme.cloud : AppTheme.accent
                }
            }

            Label {
                Layout.fillWidth: true
                visible: AppAi.connected && AppAi.textModel !== ""
                text: AppAi.speechModel !== ""
                      ? qsTr("Using %1 to understand and %2 to speak.").arg(AppAi.textModel).arg(AppAi.speechModel)
                      : qsTr("Using %1 for text.").arg(AppAi.textModel)
                color: AppTheme.ink3
                font.pixelSize: 12
                wrapMode: Text.Wrap
            }

            Rectangle {
                visible: AppAi.usageThisMonth.length > 0
                Layout.fillWidth: true
                Layout.preferredHeight: 1
                color: AppTheme.hairline
            }

            ColumnLayout {
                Layout.fillWidth: true
                visible: AppAi.usageThisMonth.length > 0
                spacing: 6
                Repeater {
                    model: AppAi.usageThisMonth
                    delegate: RowLayout {
                        id: usageRow
                        required property var modelData
                        Layout.fillWidth: true
                        Label {
                            Layout.fillWidth: true
                            text: {
                                const names = {
                                    listen: qsTr("Listening"), ask: qsTr("Asking"), explain: qsTr("Explaining"),
                                    define: qsTr("Defining"), translate: qsTr("Translating"), whoswho: qsTr("Who's who"),
                                    director: qsTr("Narration notes"), cast: qsTr("Full cast"), embed: qsTr("Search by meaning"),
                                    recap: qsTr("Recaps"), "voice design": qsTr("Designing voices"),
                                    voices: qsTr("Voice lists"), illustrate: qsTr("Illustrations")
                                }
                                return names[usageRow.modelData.feature] || String(usageRow.modelData.feature || "")
                            }
                            color: AppTheme.ink2
                            font.pixelSize: 12
                        }
                        Label {
                            text: usageRow.modelData.audioMinutes > 0.5
                                  ? qsTr("%1 · %n min of audio", "", Math.round(usageRow.modelData.audioMinutes)).arg(budgetSheet.money(usageRow.modelData.cost))
                                  : qsTr("%1 · %n requests", "", usageRow.modelData.requests).arg(budgetSheet.money(usageRow.modelData.cost))
                            color: AppTheme.ink3
                            font.pixelSize: 12
                            font.features: ({ "tnum": 1 })
                        }
                    }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                visible: AppAi.spentThisMonth > 0 || AppAi.usageThisMonth.length > 0
                Item { Layout.fillWidth: true }
                TextButton {
                    size: "compact"
                    ghost: true
                    text: budgetSheet.confirmingResetUsage ? qsTr("Reset this month?") : qsTr("Reset counter")
                    Accessible.role: Accessible.Button
                    Accessible.name: budgetSheet.confirmingResetUsage ? qsTr("Confirm reset monthly usage counter") : qsTr("Reset monthly usage counter")
                    onClicked: {
                        if (!budgetSheet.confirmingResetUsage) {
                            budgetSheet.confirmingResetUsage = true
                            return
                        }
                        budgetSheet.confirmingResetUsage = false
                        AppAi.resetUsageThisMonth()
                        if (budgetSheet.toastHost)
                            budgetSheet.toastHost.show(qsTr("Monthly usage counter reset"))
                    }
                }
            }

            Label {
                Layout.fillWidth: true
                text: AppAi.canSpeak
                      ? qsTr("Listening is about %1 an hour, or half that for books you download for offline. Asking about a book costs a few cents. These are estimates; %2's bill is the final word.")
                            .arg(budgetSheet.money(AppAi.listeningCost(60))).arg(AppAi.providerName)
                      : qsTr("Asking about a book costs a few cents. These are estimates; %1's bill is the final word.")
                            .arg(AppAi.providerName)
                color: AppTheme.ink4
                font.pixelSize: 12
                wrapMode: Text.Wrap
                lineHeight: 1.35
            }
        }
    }
}
