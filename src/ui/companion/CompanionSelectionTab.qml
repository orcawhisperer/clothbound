pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ClothboundCore
import "../components"

import "../components/Icons.js" as Icons
import "../components/Ui.js" as Ui

// Selection action tab (Define, Explain, Translate) with target language
// picker, quoted source passage, read-aloud, and follow-up handoff to Ask.
Flickable {
    id: tabRoot

    property string throttledAnswer: ""
    property string throttledRendered: ""
    property int throttledFormat: TextEdit.MarkdownText
    property bool copied: false

    readonly property string speakerIcon: "M4.5 9.5 H8.5 L13.5 5.5 V18.5 L8.5 14.5 H4.5 Z M16.5 9 A4.2 4.2 0 0 1 16.5 15 M19 6.5 A7.5 7.5 0 0 1 19 17.5"
    readonly property bool tabBusy: AppCompanion.busy && ["define", "explain", "translate"].indexOf(AppCompanion.feature) >= 0
    readonly property string activeFeature: tabRoot.tabBusy
        ? AppCompanion.feature
        : (AppCompanion.selectionFeature !== "" ? AppCompanion.selectionFeature
           : (["define", "explain", "translate"].indexOf(AppCompanion.feature) >= 0 ? AppCompanion.feature : ""))
    readonly property string activeSubject: tabRoot.tabBusy
        ? AppCompanion.subject
        : (AppCompanion.selectionSubject !== "" ? AppCompanion.selectionSubject : AppCompanion.subject)
    readonly property string displayAnswer: tabRoot.tabBusy
        ? AppCompanion.answer
        : (AppCompanion.selectionAnswer !== "" ? AppCompanion.selectionAnswer
           : (["define", "explain", "translate"].indexOf(AppCompanion.feature) >= 0 ? AppCompanion.answer : ""))
    readonly property string displayWhere: tabRoot.tabBusy
        ? AppCompanion.where
        : (AppCompanion.selectionWhere !== "" ? AppCompanion.selectionWhere : AppCompanion.where)
    readonly property bool displayWhereLocal: tabRoot.tabBusy
        ? AppCompanion.whereLocal
        : (AppCompanion.selectionFeature !== "" ? AppCompanion.selectionWhereLocal : AppCompanion.whereLocal)
    readonly property string tabProblem: ["define", "explain", "translate"].indexOf(AppCompanion.feature) >= 0 ? AppCompanion.problem : ""

    signal saveAsNote(string quote, string note)
    signal showAiSettingsRequested()
    signal toastMessage(string message)
    signal askFollowUp(string subject)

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

    clip: true
    contentHeight: selectionColumn.implicitHeight + 36
    boundsBehavior: Flickable.StopAtBounds
    maximumFlickVelocity: 4500
    flickDeceleration: 2200
    pixelAligned: true
    Accessible.role: Accessible.Pane
    Accessible.name: tabRoot.activeFeature === "define" ? qsTr("Define")
                   : tabRoot.activeFeature === "translate" ? qsTr("Translate")
                   : qsTr("Explain")
    ScrollBar.vertical: ScrollBar {}
    SmoothWheel { stepSize: 115 }

    Timer {
        id: copiedTimer
        interval: 1500
        onTriggered: tabRoot.copied = false
    }

    ColumnLayout {
        id: selectionColumn
        x: 16
        y: 18
        width: tabRoot.width - 32
        spacing: 14

        RowLayout {
            Layout.fillWidth: true
            visible: tabRoot.activeFeature === "translate"
            spacing: 8
            Label {
                text: qsTr("Translate into")
                color: AppTheme.ink3
                font.pixelSize: 12
            }
            ComboBox {
                id: languagePicker
                Layout.fillWidth: true
                model: AppCompanion.targetLanguages
                currentIndex: Math.max(0, AppCompanion.targetLanguages.indexOf(AppCompanion.targetLanguage))
                Accessible.role: Accessible.ComboBox
                Accessible.name: qsTr("Translate into language")
                onActivated: (index) => {
                    const chosen = String(AppCompanion.targetLanguages[index] || "")
                    if (chosen !== "" && chosen !== AppCompanion.targetLanguage) {
                        AppCompanion.targetLanguage = chosen
                        AppCompanion.retranslate()
                    }
                }
            }
        }

        Rectangle {
            Layout.fillWidth: true
            visible: tabRoot.activeSubject !== ""
            implicitHeight: quoteLabel.implicitHeight + 18
            radius: Ui.radius(8, AppTheme.radius)
            color: Ui.tint(AppTheme.ink1, 0.03)
            Rectangle {
                anchors.left: parent.left
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                anchors.topMargin: 8
                anchors.bottomMargin: 8
                anchors.leftMargin: 8
                width: 2
                radius: 1
                color: AppTheme.accentSoft
            }
            Label {
                id: quoteLabel
                anchors.fill: parent
                anchors.leftMargin: 18
                anchors.rightMargin: 12
                anchors.topMargin: 9
                anchors.bottomMargin: 9
                text: "“" + tabRoot.activeSubject + "”"
                color: AppTheme.ink3
                font.pixelSize: 14
                font.italic: true
                font.family: "Literata"
                wrapMode: Text.Wrap
                maximumLineCount: 6
                elide: Text.ElideRight
                lineHeight: 1.45
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            visible: tabRoot.tabBusy && tabRoot.throttledAnswer === ""
            spacing: 10
            Skeleton { Layout.fillWidth: true; Layout.preferredHeight: 14 }
            Skeleton { Layout.fillWidth: true; Layout.rightMargin: 22; Layout.preferredHeight: 14 }
            Skeleton { Layout.fillWidth: true; Layout.rightMargin: 48; Layout.preferredHeight: 14 }
            Skeleton { Layout.fillWidth: true; Layout.topMargin: 6; Layout.rightMargin: 12; Layout.preferredHeight: 14 }
            Skeleton { Layout.fillWidth: true; Layout.rightMargin: 76; Layout.preferredHeight: 14 }
        }

        TextEdit {
            id: selectionProse
            readonly property bool streaming: tabRoot.tabBusy
            readonly property string staticRaw: selectionProse.streaming ? "" : tabRoot.displayAnswer
            readonly property bool staticMath: selectionProse.staticRaw !== "" && AppCompanion.hasMath(selectionProse.staticRaw)
            Layout.fillWidth: true
            readOnly: true
            selectByMouse: true
            wrapMode: Text.Wrap
            color: AppTheme.ink2
            selectionColor: AppTheme.accentSoft
            font.pixelSize: 15
            font.family: "Literata"
            visible: selectionProse.streaming ? (tabRoot.throttledAnswer !== "") : (selectionProse.staticRaw !== "")
            textFormat: selectionProse.streaming ? tabRoot.throttledFormat : (selectionProse.staticMath ? TextEdit.RichText : TextEdit.MarkdownText)
            text: selectionProse.streaming ? tabRoot.throttledRendered
                  : (selectionProse.staticRaw === "" ? ""
                     : (selectionProse.staticMath ? AppCompanion.formatDisplayHtml(selectionProse.staticRaw, AppTheme.fill)
                                                  : AppCompanion.sanitizeMarkdown(selectionProse.staticRaw)))
        }

        RowLayout {
            id: workingRow
            Layout.fillWidth: true
            visible: tabRoot.tabBusy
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
            Layout.fillWidth: true
            visible: tabRoot.tabProblem !== ""
            implicitHeight: errCol.implicitHeight + 20
            radius: Ui.radius(10, AppTheme.radius)
            color: Ui.tint(AppTheme.danger, 0.08)
            border.width: 1
            border.color: Ui.tint(AppTheme.danger, 0.24)
            ColumnLayout {
                id: errCol
                anchors.fill: parent
                anchors.margins: 10
                spacing: 8
                Label {
                    Layout.fillWidth: true
                    text: tabRoot.tabProblem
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

        RowLayout {
            Layout.fillWidth: true
            visible: !tabRoot.tabBusy && tabRoot.displayAnswer !== "" && tabRoot.displayWhere !== ""
            spacing: 6
            Glyph {
                Layout.preferredWidth: 12
                Layout.preferredHeight: 12
                stroke: 2.0
                path: tabRoot.displayWhereLocal ? Icons.computer : Icons.cloud
                color: AppTheme.ink4
            }
            Label {
                Layout.fillWidth: true
                text: tabRoot.displayWhere
                color: AppTheme.ink4
                font.pixelSize: 11
                wrapMode: Text.Wrap
            }
        }

        Flow {
            Layout.fillWidth: true
            visible: !tabRoot.tabBusy && tabRoot.displayAnswer !== ""
            spacing: 8
            TextButton {
                size: "compact"
                text: tabRoot.copied ? qsTr("Copied ✓") : qsTr("Copy")
                Accessible.role: Accessible.Button
                onClicked: {
                    AppReader.copyText(tabRoot.displayAnswer)
                    tabRoot.copied = true
                    copiedTimer.restart()
                    tabRoot.toastMessage(qsTr("Copied"))
                }
            }
            AbstractButton {
                id: speakBtn
                readonly property bool isThisItem: AppNarration.speakingResponseId === "selection"
                readonly property bool bufferingThis: speakBtn.isThisItem && AppNarration.responseBuffering
                readonly property bool activeThis: speakBtn.isThisItem && AppNarration.speakingResponse
                readonly property bool stopping: speakBtn.activeThis && !speakBtn.bufferingThis

                implicitHeight: 28
                implicitWidth: speakRow.implicitWidth + 20
                hoverEnabled: true
                focusPolicy: Qt.TabFocus
                Accessible.role: Accessible.Button
                Accessible.name: speakBtn.activeThis ? qsTr("Stop reading response") : qsTr("Listen to response")
                HoverHandler { cursorShape: Qt.PointingHandCursor }
                ToolTip.visible: speakBtn.hovered
                ToolTip.delay: 500
                ToolTip.text: speakBtn.bufferingThis ? qsTr("Preparing voice…")
                            : speakBtn.stopping ? qsTr("Stop reading aloud")
                            : qsTr("Read response aloud")
                onClicked: {
                    if (speakBtn.activeThis || speakBtn.bufferingThis)
                        AppNarration.stopResponse()
                    else
                        AppNarration.speakResponse(tabRoot.displayAnswer, "selection")
                }
                background: Rectangle {
                    radius: Ui.radius(7, AppTheme.radius)
                    color: speakBtn.activeThis
                         ? (speakBtn.pressed ? Ui.tint(AppTheme.accent, 0.28)
                            : speakBtn.hovered ? Ui.tint(AppTheme.accent, 0.22) : AppTheme.accentSoft)
                         : (speakBtn.pressed ? Ui.tint(AppTheme.ink1, 0.16)
                            : speakBtn.hovered ? Ui.tint(AppTheme.ink1, 0.12) : Ui.tint(AppTheme.ink1, 0.08))
                    border.width: speakBtn.activeThis ? 1 : 0
                    border.color: Ui.tint(AppTheme.accent, 0.42)
                    Behavior on color { enabled: !AppTheme.reducedMotion; ColorAnimation { duration: 100 } }
                    Rectangle {
                        anchors.fill: parent
                        anchors.margins: -3
                        visible: speakBtn.visualFocus
                        radius: Ui.radius(10, AppTheme.radius)
                        color: "transparent"
                        border.width: 2
                        border.color: AppTheme.accent
                    }
                }
                contentItem: Item {
                    Row {
                        id: speakRow
                        anchors.centerIn: parent
                        spacing: 6
                        Glyph {
                            visible: !speakBtn.activeThis && !speakBtn.bufferingThis
                            anchors.verticalCenter: parent.verticalCenter
                            width: 14
                            height: 14
                            stroke: 1.85
                            path: tabRoot.speakerIcon
                            color: AppTheme.ink1
                        }
                        BusyIndicator {
                            visible: speakBtn.bufferingThis
                            running: speakBtn.bufferingThis
                            anchors.verticalCenter: parent.verticalCenter
                            padding: 0
                            implicitWidth: 15
                            implicitHeight: 15
                            palette.highlight: AppTheme.accentInk
                        }
                        Rectangle {
                            visible: speakBtn.stopping
                            anchors.verticalCenter: parent.verticalCenter
                            width: 9
                            height: 9
                            radius: 2
                            color: AppTheme.accentInk
                        }
                        Label {
                            anchors.verticalCenter: parent.verticalCenter
                            text: speakBtn.activeThis ? qsTr("Stop") : qsTr("Listen")
                            color: speakBtn.activeThis ? AppTheme.accentInk : AppTheme.ink1
                            font.pixelSize: 12
                            font.weight: speakBtn.activeThis ? Font.DemiBold : Font.Medium
                        }
                    }
                }
            }
            TextButton {
                size: "compact"
                text: qsTr("Save as note")
                Accessible.role: Accessible.Button
                onClicked: {
                    const quote = tabRoot.activeSubject || tabRoot.placeLabel(AppReader.chapter)
                    tabRoot.saveAsNote(quote, tabRoot.displayAnswer)
                }
            }
            TextButton {
                size: "compact"
                ghost: true
                visible: AppAi.hasKey || AppAi.hasLocal
                text: qsTr("Ask follow-up")
                Accessible.role: Accessible.Button
                onClicked: tabRoot.askFollowUp(tabRoot.activeSubject)
            }
        }
    }
}
