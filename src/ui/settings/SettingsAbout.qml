pragma ComponentBehavior: Bound

import ClothboundCore
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../components"

import "../components/Format.js" as Format
import "../components/Icons.js" as Icons

// Settings › About: version, licence, diagnostics summary, and credits.
ColumnLayout {
    id: page

    property var toastHost: null

    signal showWelcomeRequested(string mode)

    spacing: 16

    function prepare() {
        AppSystemCheck.refresh()
    }
    function showToast(message) {
        if (page.toastHost)
            page.toastHost.show(message)
    }

    readonly property var machineInfo: AppSystemCheck.machine || ({})
    readonly property string versionString: AppRuntime.version || Qt.application.version
    readonly property string hardwareSummary: {
        const parts = []
        if (page.machineInfo.architecture)
            parts.push(page.machineInfo.architecture)
        if (page.machineInfo.cores > 0)
            parts.push(qsTr("%n cores", "", page.machineInfo.cores))
        if (page.machineInfo.memoryGb > 0)
            parts.push(qsTr("%1 GB RAM").arg(Math.round(page.machineInfo.memoryGb)))
        if (page.machineInfo.graphics)
            parts.push(page.machineInfo.graphicsMemoryGb > 0
                       ? qsTr("%1 (%2 GB)").arg(page.machineInfo.graphics).arg(Math.round(page.machineInfo.graphicsMemoryGb))
                       : page.machineInfo.graphics)
        return parts.length > 0 ? parts.join(" · ") : Qt.platform.os
    }
    readonly property string presetLabel: AppAi.preset === "local" ? qsTr("This computer")
                                        : AppAi.preset === "hybrid" ? qsTr("Hybrid")
                                        : qsTr("Cloud")
    readonly property string appearanceLabel: AppTheme.appearance === "dark" ? qsTr("Dark")
                                            : AppTheme.appearance === "light" ? qsTr("Light")
                                            : qsTr("Match desktop")
    readonly property string aiSummary: {
        const parts = [page.presetLabel]
        if (AppAi.hasKey) {
            parts.push(AppAi.connected ? qsTr("%1 connected").arg(AppAi.providerName)
                     : AppAi.checkFailed ? qsTr("%1 error").arg(AppAi.providerName)
                     : qsTr("%1 key saved").arg(AppAi.providerName))
        }
        if (AppAi.hasLocal)
            parts.push(AppAi.localName + (AppAi.localTextModel ? " (" + AppAi.localTextModel + ")" : ""))
        return parts.join(" · ")
    }
    readonly property string speechSummary: {
        if (!AppVoicePacks.supported)
            return qsTr("Unsupported processor")
        const engine = AppVoicePacks.engineInstalled
                     ? qsTr("Sherpa-ONNX %1 (%2 voices)").arg(AppVoicePacks.engineVersion).arg(AppVoicePacks.installedVoiceCount)
                     : qsTr("Not downloaded")
        const exportTool = AppAudioCache.ffmpegAvailable ? qsTr("ffmpeg ready") : qsTr("ffmpeg missing")
        return engine + " · " + exportTool
    }

    function diagnosticsText() {
        const osName = page.machineInfo.os || Qt.platform.os
        const platformBits = []
        if (page.machineInfo.architecture)
            platformBits.push(page.machineInfo.architecture)
        if (page.machineInfo.sandbox)
            platformBits.push("Flatpak: " + page.machineInfo.sandbox)
        const qtParts = []
        if (page.machineInfo.qtVersion)
            qtParts.push("Qt " + page.machineInfo.qtVersion)
        if (page.machineInfo.displayPlatform)
            qtParts.push(page.machineInfo.displayPlatform)
        const lines = [
            "Clothbound " + page.versionString,
            "Platform: " + osName + (platformBits.length > 0 ? " (" + platformBits.join(", ") + ")" : "")
        ]
        if (qtParts.length > 0)
            lines.push("Runtime: " + qtParts.join(" · "))
        lines.push(
            "Hardware: " + page.hardwareSummary,
            "Language: " + AppTranslator.language,
            "Appearance: " + AppTheme.appearance + (AppTheme.omarchy ? " (Omarchy)" : " (desktop)")
                + (AppTheme.reducedMotion ? ", reduced motion" : ""),
            "Library: " + AppLibrary.bookCount + " books, " + AppLibrary.folders.length + " folders"
                + ", FTS5 " + (AppLibraryIndex.available ? "ready (" + AppLibraryIndex.bookCount + " indexed)" : "unavailable"),
            "Intelligence: " + page.aiSummary,
            "Built-in speech: " + page.speechSummary,
            "Audio cache: " + Format.size(AppAudioCache.megabytes * 1024 * 1024, Qt.locale())
                + " (" + AppAudioCache.clipCount + " clips)"
        )
        return lines.join("\n")
    }

    function reportIssueUrl() {
        return "https://github.com/orcawhisperer/clothbound/issues/new?template=bug_report.yml&environment="
               + encodeURIComponent(page.diagnosticsText())
    }

    SettingsCard {
        RowLayout {
            Layout.fillWidth: true
            spacing: 16
            Image {
                source: "qrc:/clothbound.svg"
                sourceSize.width: 56
                sourceSize.height: 56
                Layout.preferredWidth: 56
                Layout.preferredHeight: 56
            }
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 3
                Label {
                    text: "Clothbound"
                    color: AppTheme.ink1
                    font.family: "Literata"
                    font.pixelSize: 22
                    font.weight: Font.DemiBold
                }
                Label {
                    text: qsTr("Version %1").arg(page.versionString)
                    color: AppTheme.ink3
                    font.pixelSize: 13
                }
                Label {
                    Layout.fillWidth: true
                    text: AppTheme.omarchyAvailable
                          ? qsTr("An ebook reader for Omarchy. GPL-3.0-or-later licensed.")
                          : qsTr("A Linux ebook reader. GPL-3.0-or-later licensed.")
                    color: AppTheme.ink2
                    font.pixelSize: 13
                    wrapMode: Text.Wrap
                }
                AbstractButton {
                    id: websiteLink
                    hoverEnabled: true
                    padding: 0
                    implicitWidth: websiteLabel.implicitWidth
                    implicitHeight: websiteLabel.implicitHeight
                    Accessible.name: "clothbound.app"
                    Accessible.role: Accessible.Link
                    onClicked: Qt.openUrlExternally("https://clothbound.app")
                    contentItem: Label {
                        id: websiteLabel
                        text: "clothbound.app"
                        color: AppTheme.accentInk
                        font.pixelSize: 12
                        font.underline: websiteLink.hovered || websiteLink.activeFocus
                    }
                    HoverHandler { cursorShape: Qt.PointingHandCursor }
                }
            }
        }
        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: AppTheme.hairline }
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            TextButton {
                size: "compact"
                text: qsTr("What's new")
                onClicked: page.showWelcomeRequested("whatsnew")
            }
            TextButton {
                size: "compact"
                ghost: true
                text: qsTr("Welcome guide")
                onClicked: page.showWelcomeRequested("welcome")
            }
        }
    }

    SettingsCard {
        title: qsTr("Diagnostics")
        glyph: Icons.info
        description: qsTr("Environment summary for bug reports. Never includes API keys or book titles.")
        headerExtra: RowLayout {
            spacing: 8
            TextButton {
                size: "compact"
                ghost: true
                glyph: Icons.external
                text: qsTr("Report issue")
                onClicked: {
                    AppReader.copyText(page.diagnosticsText())
                    Qt.openUrlExternally(page.reportIssueUrl())
                    page.showToast(qsTr("Diagnostics copied"))
                }
            }
            TextButton {
                size: "compact"
                glyph: Icons.copy
                text: qsTr("Copy")
                onClicked: {
                    AppReader.copyText(page.diagnosticsText())
                    page.showToast(qsTr("Diagnostics copied"))
                }
            }
        }

        GridLayout {
            Layout.fillWidth: true
            columns: 2
            columnSpacing: 16
            rowSpacing: 8

            Label { text: qsTr("Version"); color: AppTheme.ink3; font.pixelSize: 12 }
            Label {
                Layout.fillWidth: true
                text: page.versionString
                color: AppTheme.ink1
                font.pixelSize: 12
                font.features: ({ "tnum": 1 })
                elide: Text.ElideRight
            }

            Label { text: qsTr("System"); color: AppTheme.ink3; font.pixelSize: 12 }
            Label {
                Layout.fillWidth: true
                text: (page.machineInfo.os ? page.machineInfo.os + " · " : "")
                      + page.hardwareSummary
                      + (page.machineInfo.qtVersion ? " · Qt " + page.machineInfo.qtVersion : "")
                color: AppTheme.ink1
                font.pixelSize: 12
                wrapMode: Text.Wrap
            }

            Label { text: qsTr("Appearance"); color: AppTheme.ink3; font.pixelSize: 12 }
            Label {
                Layout.fillWidth: true
                text: (AppTheme.omarchy ? qsTr("Omarchy theme · %1").arg(page.appearanceLabel)
                                        : qsTr("Desktop · %1").arg(page.appearanceLabel))
                      + (AppTheme.reducedMotion ? " · " + qsTr("Reduced motion") : "")
                color: AppTheme.ink1
                font.pixelSize: 12
                wrapMode: Text.Wrap
            }

            Label { text: qsTr("Library"); color: AppTheme.ink3; font.pixelSize: 12 }
            Label {
                Layout.fillWidth: true
                text: qsTr("%n books", "", AppLibrary.bookCount)
                      + " · "
                      + (AppLibraryIndex.available ? qsTr("FTS5 ready") : qsTr("FTS5 unavailable"))
                color: AppTheme.ink1
                font.pixelSize: 12
                wrapMode: Text.Wrap
            }

            Label { text: qsTr("Intelligence"); color: AppTheme.ink3; font.pixelSize: 12 }
            Label {
                Layout.fillWidth: true
                text: page.aiSummary
                color: AppTheme.ink1
                font.pixelSize: 12
                wrapMode: Text.Wrap
            }

            Label { text: qsTr("Built-in speech"); color: AppTheme.ink3; font.pixelSize: 12 }
            Label {
                Layout.fillWidth: true
                text: page.speechSummary
                color: AppTheme.ink1
                font.pixelSize: 12
                wrapMode: Text.Wrap
            }
        }
    }

    SettingsCard {
        title: qsTr("Credits")
        glyph: Icons.bookOpen
        Label {
            Layout.fillWidth: true
            textFormat: Text.StyledText
            text: qsTr("Built-in voices use <b>sherpa-onnx</b> (Apache 2.0) with <b>ONNX Runtime</b> (MIT) and <b>espeak-ng</b> (GPL 3.0), downloaded with the voices; <b>Kokoro-82M</b> (Apache 2.0); <b>Pocket TTS</b> by Kyutai (CC BY 4.0, its voices from Kyutai's recordings); and <b>Piper</b> voices (MIT, each voice under its recording's own license, in its folder). The reading face is <b>Literata</b> and the interface face <b>Inter</b> (both OFL).")
            color: AppTheme.ink2
            font.pixelSize: 12
            wrapMode: Text.Wrap
            lineHeight: 1.4
        }
        Label {
            Layout.fillWidth: true
            text: qsTr("Clothbound reads with Qt (LGPL) and Chromium's engine.")
            color: AppTheme.ink3
            font.pixelSize: 12
            wrapMode: Text.Wrap
            lineHeight: 1.35
        }
    }
}
