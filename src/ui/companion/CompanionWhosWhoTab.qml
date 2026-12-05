pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ClothboundCore
import "../components"

import "../components/Icons.js" as Icons
import "../components/Ui.js" as Ui

// Spoiler-free "Who's who" cast list / Study "Glossary" of symbols & terms.
ListView {
    id: tabRoot

    signal jumpRequested(int chapter, int offset)
    signal showAiSettingsRequested()
    signal chooseWhereRequested()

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

    function isMathSymbolBadge(name) {
        const s = String(name || "").trim()
        return AppCompanion.studyMode && s.length > 0 && s.length <= 4
    }

    function hasNonAsciiSymbol(name) {
        return /[^\x00-\x7F]/.test(String(name || ""))
    }

    function personInitials(name) {
        const clean = String(name || "").trim().replace(/^(?:the|an?|mr\.?|mrs\.?|ms\.?|miss|dr\.?|sir|lord|lady)\s+/i, "")
        if (clean.length === 0)
            return "?"
        const parts = clean.split(/\s+/).filter(p => p.length > 0)
        if (parts.length >= 2) {
            const pair = String(parts[0]).charAt(0) + String(parts[parts.length - 1]).charAt(0)
            return String(pair).toUpperCase()
        }
        return String(parts[0]).charAt(0).toUpperCase()
    }

    function personTint(name) {
        const key = String(name || "")
        let hash = 0
        for (let i = 0; i < key.length; ++i)
            hash = ((hash << 5) - hash + key.charCodeAt(i)) | 0
        const paletteDark = ["#2a3548", "#342d46", "#25393a", "#3f3328", "#3d2b36", "#2b382f"]
        const paletteLight = ["#dfe7f5", "#e9e2f6", "#dceeed", "#f3e7d8", "#f2e1ea", "#e0eee4"]
        const set = AppTheme.light ? paletteLight : paletteDark
        return set[Math.abs(hash) % set.length]
    }

    anchors.leftMargin: 8
    anchors.rightMargin: 8
    topMargin: 10
    bottomMargin: 10
    clip: true
    spacing: 0
    model: AppCompanion.people
    boundsBehavior: Flickable.StopAtBounds
    maximumFlickVelocity: 4500
    flickDeceleration: 2200
    pixelAligned: true
    Accessible.role: Accessible.List
    Accessible.name: AppCompanion.studyMode ? qsTr("Glossary") : qsTr("Who's who")
    ScrollBar.vertical: ScrollBar {}
    SmoothWheel { stepSize: 115 }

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

    header: ColumnLayout {
        width: tabRoot.width
        spacing: 8

        Rectangle {
            Layout.fillWidth: true
            Layout.leftMargin: 8
            Layout.rightMargin: 8
            visible: !AppAi.hasKey && !AppAi.hasLocal && AppCompanion.people.length === 0 && !AppCompanion.busy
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
                        size: "compact"
                        primary: true
                        text: qsTr("Choose where it runs")
                        Accessible.role: Accessible.Button
                        onClicked: tabRoot.chooseWhereRequested()
                    }
                    TextButton {
                        size: "compact"
                        ghost: true
                        text: qsTr("Settings")
                        Accessible.role: Accessible.Button
                        onClicked: tabRoot.showAiSettingsRequested()
                    }
                }
            }
        }

        RowLayout {
            id: workingRow
            Layout.fillWidth: true
            Layout.leftMargin: 8
            Layout.rightMargin: 8
            visible: AppCompanion.feature === "whoswho" && AppCompanion.busy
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

        ColumnLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 8
            Layout.rightMargin: 8
            visible: AppCompanion.feature === "whoswho" && AppCompanion.busy && AppCompanion.people.length === 0
            spacing: 14
            Repeater {
                model: 4
                delegate: RowLayout {
                    required property int index
                    Layout.fillWidth: true
                    spacing: 12
                    Skeleton { Layout.preferredWidth: 32; Layout.preferredHeight: 32; radius: 16 }
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 6
                        Skeleton { Layout.preferredWidth: 110; Layout.preferredHeight: 12 }
                        Skeleton { Layout.fillWidth: true; Layout.preferredHeight: 11 }
                        Skeleton { Layout.fillWidth: true; Layout.rightMargin: 44; Layout.preferredHeight: 11 }
                    }
                }
            }
        }

        Rectangle {
            id: whoErrCard
            readonly property string message: AppCompanion.feature === "whoswho" ? AppCompanion.problem : ""
            Layout.fillWidth: true
            Layout.leftMargin: 8
            Layout.rightMargin: 8
            visible: whoErrCard.message !== ""
            implicitHeight: whoErrCol.implicitHeight + 20
            radius: Ui.radius(10, AppTheme.radius)
            color: Ui.tint(AppTheme.danger, 0.08)
            border.width: 1
            border.color: Ui.tint(AppTheme.danger, 0.24)
            ColumnLayout {
                id: whoErrCol
                anchors.fill: parent
                anchors.margins: 10
                spacing: 8
                Label {
                    Layout.fillWidth: true
                    text: whoErrCard.message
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
                        onClicked: AppCompanion.refreshWhosWho()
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

        ColumnLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 8
            Layout.rightMargin: 8
            Layout.topMargin: 6
            visible: (AppAi.hasKey || AppAi.hasLocal) && AppCompanion.peopleLoaded
                     && !AppCompanion.busy && AppCompanion.problem === "" && AppCompanion.people.length === 0
            spacing: 8
            Label {
                Layout.fillWidth: true
                text: AppCompanion.studyMode
                      ? qsTr("No symbols, acronyms, or glossary terms found yet.")
                      : qsTr("No named characters found up to %1.").arg(tabRoot.placeLabel(AppReader.chapter))
                color: AppTheme.ink3
                font.pixelSize: 13
                wrapMode: Text.Wrap
            }
            TextButton {
                size: "compact"
                text: qsTr("Scan again")
                Accessible.role: Accessible.Button
                onClicked: AppCompanion.refreshWhosWho()
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 8
            Layout.rightMargin: 8
            Layout.topMargin: 6
            visible: (AppAi.hasKey || AppAi.hasLocal) && !AppCompanion.peopleLoaded
                     && !AppCompanion.busy && AppCompanion.problem === "" && AppCompanion.people.length === 0
            spacing: 10
            Label {
                Layout.fillWidth: true
                text: AppCompanion.studyMode
                      ? qsTr("Extract mathematical symbols, acronyms, and key terms with jump links to where each is first defined.")
                      : qsTr("Build a spoiler-free cast list of everyone introduced up to %1.").arg(tabRoot.placeLabel(AppReader.chapter))
                color: AppTheme.ink3
                font.pixelSize: 13
                wrapMode: Text.Wrap
                lineHeight: 1.5
            }
            TextButton {
                size: "compact"
                primary: true
                text: AppCompanion.studyMode ? qsTr("Build glossary") : qsTr("Scan characters")
                Accessible.role: Accessible.Button
                onClicked: AppCompanion.whosWho()
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 8
            Layout.rightMargin: 8
            Layout.bottomMargin: 4
            visible: AppCompanion.people.length > 0 && !AppCompanion.busy
            spacing: 8
            RowLayout {
                Layout.fillWidth: true
                spacing: 6
                Glyph {
                    Layout.preferredWidth: 12
                    Layout.preferredHeight: 12
                    stroke: 2.0
                    path: AppCompanion.peopleWhereLocal ? Icons.computer : Icons.cloud
                    color: AppTheme.ink4
                }
                Label {
                    id: whoProvLabel
                    Layout.fillWidth: true
                    readonly property bool isWholeDoc: AppCompanion.studyMode && AppCompanion.peopleChapter < 0
                    readonly property string place: tabRoot.placeLabel(AppCompanion.peopleChapter >= 0 ? AppCompanion.peopleChapter : AppReader.chapter)
                    text: whoProvLabel.isWholeDoc
                          ? (AppCompanion.peopleWhere ? qsTr("Whole document · %1").arg(AppCompanion.peopleWhere) : qsTr("Whole document"))
                          : (AppCompanion.peopleWhere ? qsTr("Up to %1 · %2").arg(whoProvLabel.place).arg(AppCompanion.peopleWhere) : qsTr("Up to %1").arg(whoProvLabel.place))
                    color: AppTheme.ink4
                    font.pixelSize: 11
                    wrapMode: Text.Wrap
                }
            }
            TextButton {
                size: "compact"
                ghost: true
                text: qsTr("Refresh")
                Accessible.role: Accessible.Button
                onClicked: AppCompanion.refreshWhosWho()
            }
        }
    }

    delegate: ColumnLayout {
        id: personItem
        required property var modelData
        required property int index
        readonly property string personName: String(personItem.modelData.name || "")
        readonly property string personAlso: String(personItem.modelData.also || "")
        readonly property string personChapter: String(personItem.modelData.chapter || "")
        readonly property bool hasChapterIndex: personItem.modelData.chapterIndex !== undefined && Number(personItem.modelData.chapterIndex) >= 0
        readonly property bool symbolBadge: tabRoot.isMathSymbolBadge(personItem.personName)
        readonly property bool serifSymbol: personItem.symbolBadge && tabRoot.hasNonAsciiSymbol(personItem.personName)
        width: tabRoot.width
        spacing: 0
        Accessible.role: Accessible.ListItem
        Accessible.name: personItem.personAlso !== "" ? (personItem.personName + ", " + personItem.personAlso) : personItem.personName

        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 8
            Layout.rightMargin: 8
            Layout.topMargin: 10
            Layout.bottomMargin: 10
            spacing: 12

            Rectangle {
                Layout.alignment: Qt.AlignTop
                Layout.preferredWidth: 32
                Layout.preferredHeight: 32
                radius: AppCompanion.studyMode ? Ui.radius(8, AppTheme.radius) : 16
                color: tabRoot.personTint(personItem.personName)
                Label {
                    anchors.centerIn: parent
                    width: parent.width - 4
                    horizontalAlignment: Text.AlignHCenter
                    elide: Text.ElideRight
                    text: personItem.symbolBadge
                          ? personItem.personName.trim()
                          : tabRoot.personInitials(personItem.personName)
                    color: AppTheme.ink1
                    font.family: personItem.serifSymbol ? "Literata" : ""
                    font.italic: personItem.serifSymbol
                    font.pixelSize: personItem.serifSymbol ? 15
                                  : (personItem.symbolBadge && personItem.personName.trim().length >= 3 ? 9 : 11)
                    font.weight: personItem.serifSymbol ? Font.Medium : Font.DemiBold
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 3
                Label {
                    Layout.fillWidth: true
                    text: personItem.personName + (personItem.personAlso !== "" ? " · " + personItem.personAlso : "")
                    color: AppTheme.ink1
                    font.pixelSize: 13
                    font.weight: Font.DemiBold
                    wrapMode: Text.Wrap
                }
                Label {
                    id: personDefLabel
                    Layout.fillWidth: true
                    readonly property string defRaw: String(personItem.modelData.who || "")
                    readonly property bool defMath: AppCompanion.hasMath(personDefLabel.defRaw)
                    textFormat: personDefLabel.defMath ? Text.RichText : Text.PlainText
                    text: personDefLabel.defMath ? AppCompanion.formatDisplayHtml(personDefLabel.defRaw, AppTheme.fill) : personDefLabel.defRaw
                    color: AppTheme.ink3
                    font.pixelSize: 13
                    wrapMode: Text.Wrap
                    lineHeight: 1.45
                }
                JumpChip {
                    Layout.topMargin: 3
                    visible: personItem.hasChapterIndex
                    text: (AppCompanion.studyMode ? qsTr("First defined: %1") : qsTr("First seen: %1"))
                          .arg(personItem.personChapter !== "" ? personItem.personChapter : tabRoot.placeLabel(Number(personItem.modelData.chapterIndex) || 0))
                    tipText: AppCompanion.studyMode ? qsTr("Jump to where this first appears") : qsTr("Jump to first appearance")
                    onClicked: tabRoot.jumpRequested(Number(personItem.modelData.chapterIndex) || 0, Number(personItem.modelData.offset) || 0)
                }
                Label {
                    Layout.fillWidth: true
                    visible: !personItem.hasChapterIndex && personItem.personChapter !== ""
                    text: (AppCompanion.studyMode ? qsTr("First defined: %1") : qsTr("First seen: %1")).arg(personItem.personChapter)
                    color: AppTheme.ink4
                    font.pixelSize: 11
                }
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.leftMargin: 8
            Layout.rightMargin: 8
            Layout.preferredHeight: 1
            visible: personItem.index < AppCompanion.people.length - 1
            color: Ui.tint(AppTheme.ink1, 0.05)
        }
    }
}
