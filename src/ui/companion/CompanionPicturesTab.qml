pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Effects
import QtQuick.Layouts
import QtQuick.Window
import ClothboundCore
import "../components"

import "../components/Icons.js" as Icons
import "../components/Ui.js" as Ui

// Book illustrations tab with style chips, 4:3 empty/generating states,
// saved picture gallery, and full-size preview popup.
Item {
    id: tabRoot

    readonly property bool previewOpened: picturePreview.opened

    signal jumpRequested(int chapter, int offset)
    signal showAiSettingsRequested()

    function closePreview() {
        if (picturePreview.opened)
            picturePreview.close()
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

    ListView {
        id: pictureList
        anchors.fill: parent
        anchors.leftMargin: 16
        anchors.rightMargin: 16
        topMargin: 16
        bottomMargin: 16
        clip: true
        spacing: 16
        model: AppIllustrator.pictures
        boundsBehavior: Flickable.StopAtBounds
        maximumFlickVelocity: 4500
        flickDeceleration: 2200
        pixelAligned: true
        Accessible.role: Accessible.List
        Accessible.name: qsTr("Pictures")
        ScrollBar.vertical: ScrollBar {}
        SmoothWheel { stepSize: 115 }

        header: ColumnLayout {
            id: picHeader
            width: pictureList.width
            spacing: 12

            Flow {
                Layout.fillWidth: true
                spacing: 4
                Repeater {
                    model: AppIllustrator.styles
                    delegate: AbstractButton {
                        id: styleChip
                        required property var modelData
                        readonly property bool selected: AppIllustrator.style === String(styleChip.modelData.id || "")
                        implicitHeight: 24
                        implicitWidth: styleChipLabel.implicitWidth + 11
                        hoverEnabled: true
                        focusPolicy: Qt.TabFocus
                        Accessible.role: Accessible.RadioButton
                        Accessible.name: String(styleChip.modelData.label || "")
                        Accessible.checked: styleChip.selected
                        onClicked: AppIllustrator.style = String(styleChip.modelData.id || "auto")
                        HoverHandler { cursorShape: Qt.PointingHandCursor }
                        background: Rectangle {
                            radius: Ui.radius(12, AppTheme.radius)
                            color: styleChip.selected ? AppTheme.accentSoft
                                 : styleChip.hovered ? AppTheme.fillHover : AppTheme.fill
                            border.width: styleChip.selected ? 1 : 0
                            border.color: AppTheme.accent
                            Behavior on color { enabled: !AppTheme.reducedMotion; ColorAnimation { duration: 90 } }
                            Rectangle {
                                anchors.fill: parent
                                anchors.margins: -3
                                visible: styleChip.visualFocus
                                radius: Ui.radius(15, AppTheme.radius)
                                color: "transparent"
                                border.width: 2
                                border.color: AppTheme.accent
                            }
                        }
                        contentItem: Label {
                            id: styleChipLabel
                            text: String(styleChip.modelData.label || "")
                            color: styleChip.selected ? AppTheme.accentInk : AppTheme.ink3
                            font.pixelSize: 11
                            font.weight: styleChip.selected ? Font.Medium : Font.Normal
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                    }
                }
            }

            // 4:3 dashed empty state card when no illustrations exist for this book yet.
            Item {
                id: emptyFrame
                visible: AppIllustrator.pictures.length === 0 && !AppIllustrator.busy
                Layout.fillWidth: true
                Layout.preferredHeight: Math.round(emptyFrame.width * 0.75)

                Rectangle {
                    anchors.fill: parent
                    radius: Ui.radius(12, AppTheme.radius)
                    color: Ui.tint(AppTheme.ink1, 0.025)
                }

                Canvas {
                    id: dashedFrame
                    anchors.fill: parent
                    readonly property real corner: Ui.radius(12, AppTheme.radius)
                    readonly property color strokeColor: Ui.tint(AppTheme.ink1, 0.24)
                    onVisibleChanged: if (dashedFrame.visible) dashedFrame.requestPaint()
                    onWidthChanged: if (dashedFrame.visible) dashedFrame.requestPaint()
                    onHeightChanged: if (dashedFrame.visible) dashedFrame.requestPaint()
                    onCornerChanged: if (dashedFrame.visible) dashedFrame.requestPaint()
                    onStrokeColorChanged: if (dashedFrame.visible) dashedFrame.requestPaint()
                    onPaint: {
                        const g = dashedFrame.getContext("2d")
                        g.reset()
                        const w = dashedFrame.width - 1
                        const h = dashedFrame.height - 1
                        const r = Math.min(dashedFrame.corner, w / 2, h / 2)
                        g.strokeStyle = dashedFrame.strokeColor
                        g.lineWidth = 1
                        g.setLineDash([5, 4])
                        g.beginPath()
                        g.moveTo(0.5 + r, 0.5)
                        g.lineTo(0.5 + w - r, 0.5)
                        if (r > 0) g.arcTo(0.5 + w, 0.5, 0.5 + w, 0.5 + r, r)
                        g.lineTo(0.5 + w, 0.5 + h - r)
                        if (r > 0) g.arcTo(0.5 + w, 0.5 + h, 0.5 + w - r, 0.5 + h, r)
                        g.lineTo(0.5 + r, 0.5 + h)
                        if (r > 0) g.arcTo(0.5, 0.5 + h, 0.5, 0.5 + h - r, r)
                        g.lineTo(0.5, 0.5 + r)
                        if (r > 0) g.arcTo(0.5, 0.5, 0.5 + r, 0.5, r)
                        g.closePath()
                        g.stroke()
                    }
                }

                ColumnLayout {
                    anchors.centerIn: parent
                    width: emptyFrame.width - 40
                    spacing: 8
                    Glyph {
                        Layout.alignment: Qt.AlignHCenter
                        Layout.preferredWidth: 28
                        Layout.preferredHeight: 28
                        stroke: 1.5
                        path: Icons.picture
                        color: AppTheme.ink3
                    }
                    Label {
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignHCenter
                        text: qsTr("Picture this scene")
                        color: AppTheme.ink2
                        font.pixelSize: 13
                        font.weight: Font.Medium
                    }
                    Label {
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignHCenter
                        text: qsTr("Drawn from the page you’re on, or from words you select and right-click.")
                        color: AppTheme.ink3
                        font.pixelSize: 12
                        wrapMode: Text.Wrap
                        lineHeight: 1.45
                    }
                }
            }

            // 4:3 shimmering generating preview card while an illustration is in progress.
            Item {
                id: busyFrame
                visible: AppIllustrator.busy
                Layout.fillWidth: true
                Layout.preferredHeight: Math.round(busyFrame.width * 0.75)

                Skeleton {
                    anchors.fill: parent
                    radius: Ui.radius(12, AppTheme.radius)
                }
                Rectangle {
                    anchors.fill: parent
                    radius: Ui.radius(12, AppTheme.radius)
                    color: "transparent"
                    border.width: 1
                    border.color: AppTheme.hairline
                }
                ColumnLayout {
                    anchors.centerIn: parent
                    width: busyFrame.width - 40
                    spacing: 10
                    BusyIndicator {
                        Layout.alignment: Qt.AlignHCenter
                        running: AppIllustrator.busy
                        implicitWidth: 24
                        implicitHeight: 24
                    }
                    Label {
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignHCenter
                        text: AppIllustrator.status || qsTr("Drawing…")
                        color: AppTheme.ink2
                        font.pixelSize: 13
                        font.weight: Font.Medium
                        wrapMode: Text.Wrap
                    }
                    TextButton {
                        Layout.alignment: Qt.AlignHCenter
                        size: "compact"
                        text: qsTr("Stop")
                        Accessible.role: Accessible.Button
                        onClicked: AppIllustrator.stop()
                    }
                }
            }

            TextButton {
                Layout.fillWidth: true
                visible: AppIllustrator.available && AppIllustrator.budgetOk
                primary: true
                size: "large"
                enabled: !AppIllustrator.busy
                text: AppIllustrator.cost > 0
                      ? qsTr("Illustrate · about %1").arg(tabRoot.formatCents(AppIllustrator.cost))
                      : qsTr("Illustrate this page")
                Accessible.role: Accessible.Button
                onClicked: AppIllustrator.illustrate("", AppReader.chapter, AppReader.pageEnd)
            }

            Rectangle {
                Layout.fillWidth: true
                visible: (!AppIllustrator.available || !AppIllustrator.budgetOk) && AppIllustrator.problem === ""
                implicitHeight: unavailCol.implicitHeight + 20
                radius: Ui.radius(10, AppTheme.radius)
                color: Ui.tint(AppTheme.ink1, 0.04)
                border.width: 1
                border.color: AppTheme.hairline
                ColumnLayout {
                    id: unavailCol
                    anchors.fill: parent
                    anchors.margins: 10
                    spacing: 8
                    Label {
                        Layout.fillWidth: true
                        text: AppIllustrator.unavailableReason
                        color: AppTheme.ink3
                        font.pixelSize: 12
                        wrapMode: Text.Wrap
                        lineHeight: 1.45
                    }
                    TextButton {
                        size: "compact"
                        primary: true
                        text: qsTr("Open Intelligence settings")
                        Accessible.role: Accessible.Button
                        onClicked: tabRoot.showAiSettingsRequested()
                    }
                }
            }

            Rectangle {
                Layout.fillWidth: true
                visible: AppIllustrator.problem !== ""
                implicitHeight: picErrCol.implicitHeight + 20
                radius: Ui.radius(10, AppTheme.radius)
                color: Ui.tint(AppTheme.danger, 0.08)
                border.width: 1
                border.color: Ui.tint(AppTheme.danger, 0.24)
                ColumnLayout {
                    id: picErrCol
                    anchors.fill: parent
                    anchors.margins: 10
                    spacing: 8
                    Label {
                        Layout.fillWidth: true
                        text: AppIllustrator.problem
                        color: AppTheme.danger
                        font.pixelSize: 12
                        wrapMode: Text.Wrap
                        lineHeight: 1.4
                    }
                    Flow {
                        id: picErrActions
                        Layout.fillWidth: true
                        readonly property bool showRetry: AppIllustrator.canRetry && AppIllustrator.available && AppIllustrator.budgetOk
                        readonly property bool showSettings: AppIllustrator.problemIsConfig || !AppIllustrator.available || !AppIllustrator.budgetOk
                        visible: picErrActions.showRetry || picErrActions.showSettings
                        spacing: 6
                        TextButton {
                            visible: picErrActions.showRetry
                            size: "compact"
                            text: qsTr("Try again")
                            Accessible.role: Accessible.Button
                            onClicked: AppIllustrator.retryLast()
                        }
                        TextButton {
                            visible: picErrActions.showSettings
                            size: "compact"
                            primary: !picErrActions.showRetry
                            text: qsTr("Intelligence settings")
                            Accessible.role: Accessible.Button
                            onClicked: tabRoot.showAiSettingsRequested()
                        }
                        TextButton {
                            size: "compact"
                            ghost: true
                            text: qsTr("Dismiss")
                            Accessible.role: Accessible.Button
                            onClicked: AppIllustrator.clearProblem()
                        }
                    }
                }
            }

            Item { Layout.preferredHeight: AppIllustrator.pictures.length > 0 ? 4 : 0 }
        }

        delegate: ColumnLayout {
            id: picItem
            required property var modelData
            property bool confirmRemove: false
            readonly property bool fileMissing: picItem.modelData.exists === false || pictureImage.status === Image.Error
            readonly property int picRadius: Ui.radius(12, AppTheme.radius)
            width: pictureList.width
            spacing: 10

            Timer {
                id: removeResetTimer
                interval: 3500
                onTriggered: picItem.confirmRemove = false
            }

            Item {
                id: picFrame
                visible: !picItem.fileMissing
                Layout.fillWidth: true
                Layout.preferredHeight: Math.round(picFrame.width * 0.75)

                Item {
                    anchors.fill: parent
                    layer.enabled: picItem.picRadius > 0
                    layer.effect: MultiEffect {
                        maskEnabled: true
                        maskSource: picMask
                        maskThresholdMin: 0.5
                        maskSpreadAtMin: 1.0
                    }
                    Image {
                        id: pictureImage
                        anchors.fill: parent
                        source: picItem.modelData.exists === false ? "" : String(picItem.modelData.url || "")
                        fillMode: Image.PreserveAspectCrop
                        asynchronous: true
                        sourceSize.width: 768
                        mipmap: true
                        smooth: true
                    }
                }
                Item {
                    id: picMask
                    anchors.fill: parent
                    visible: false
                    layer.enabled: true
                    Rectangle {
                        anchors.fill: parent
                        radius: picItem.picRadius
                    }
                }
                Rectangle {
                    anchors.fill: parent
                    radius: picItem.picRadius
                    color: "transparent"
                    border.width: 1
                    border.color: picMouse.containsMouse ? Ui.tint(AppTheme.ink1, 0.22) : AppTheme.hairline
                    Behavior on border.color { enabled: !AppTheme.reducedMotion; ColorAnimation { duration: 110 } }
                }
                MouseArea {
                    id: picMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    Accessible.role: Accessible.Button
                    Accessible.name: qsTr("View illustration full size")
                    onClicked: (mouse) => picturePreview.show(picItem.modelData)
                    ToolTip.visible: picMouse.containsMouse
                    ToolTip.delay: 500
                    ToolTip.text: qsTr("Click to view full size")
                }
            }

            Rectangle {
                visible: picItem.fileMissing
                Layout.fillWidth: true
                Layout.preferredHeight: 112
                radius: picItem.picRadius
                color: AppTheme.fill
                border.width: 1
                border.color: AppTheme.hairline
                ColumnLayout {
                    anchors.centerIn: parent
                    spacing: 4
                    Label {
                        Layout.alignment: Qt.AlignHCenter
                        text: qsTr("Picture file is missing")
                        color: AppTheme.ink3
                        font.pixelSize: 13
                        font.weight: Font.Medium
                    }
                    Label {
                        Layout.alignment: Qt.AlignHCenter
                        text: qsTr("Use Another take to draw it again.")
                        color: AppTheme.ink4
                        font.pixelSize: 12
                    }
                }
            }

            Label {
                Layout.fillWidth: true
                visible: Boolean(picItem.modelData.caption)
                text: String(picItem.modelData.caption || "")
                color: AppTheme.quote
                font.pixelSize: 13
                font.italic: true
                font.family: "Literata"
                lineHeight: 1.5
                wrapMode: Text.Wrap
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 6
                Glyph {
                    Layout.preferredWidth: 12
                    Layout.preferredHeight: 12
                    stroke: 2.0
                    path: Icons.cloud
                    color: AppTheme.ink4
                }
                Label {
                    Layout.fillWidth: true
                    text: {
                        const base = String(picItem.modelData.where || AppIllustrator.where)
                        const place = tabRoot.placeLabel(Number(picItem.modelData.chapter) || 0)
                        const styleId = String(picItem.modelData.style || "")
                        const styleLbl = String(picItem.modelData.styleLabel || "")
                        return styleId !== "" && styleId !== "auto" && styleLbl !== ""
                             ? qsTr("%1 · %2 · %3").arg(base).arg(place).arg(styleLbl)
                             : qsTr("%1 · %2").arg(base).arg(place)
                    }
                    color: AppTheme.ink4
                    font.pixelSize: 11
                    wrapMode: Text.Wrap
                }
            }

            Flow {
                Layout.fillWidth: true
                spacing: 8
                TextButton {
                    size: "normal"
                    enabled: !picItem.fileMissing
                    text: qsTr("Save a copy")
                    Accessible.role: Accessible.Button
                    onClicked: AppIllustrator.chooseSaveCopy(Number(picItem.modelData.id) || 0)
                }
                TextButton {
                    size: "normal"
                    enabled: AppIllustrator.available && AppIllustrator.budgetOk && !AppIllustrator.busy
                    text: qsTr("Another take")
                    Accessible.role: Accessible.Button
                    onClicked: AppIllustrator.regenerate(Number(picItem.modelData.id) || 0)
                }
                TextButton {
                    size: "compact"
                    ghost: true
                    text: qsTr("Go to %1").arg(tabRoot.placeLabel(Number(picItem.modelData.chapter) || 0))
                    Accessible.role: Accessible.Button
                    onClicked: tabRoot.jumpRequested(Number(picItem.modelData.chapter) || 0, Number(picItem.modelData.offset) || 0)
                }
                TextButton {
                    size: "compact"
                    ghost: !picItem.confirmRemove
                    text: picItem.confirmRemove ? qsTr("Remove?") : qsTr("Remove")
                    Accessible.role: Accessible.Button
                    onClicked: {
                        if (picItem.confirmRemove) {
                            removeResetTimer.stop()
                            picItem.confirmRemove = false
                            AppIllustrator.remove(Number(picItem.modelData.id) || 0)
                        } else {
                            picItem.confirmRemove = true
                            removeResetTimer.restart()
                        }
                    }
                }
            }
        }
    }

    // Inline full-size picture preview modal (renders over the whole window).
    Popup {
        id: picturePreview
        property var item: null
        function show(modelData) {
            picturePreview.item = modelData
            picturePreview.open()
        }
        onClosed: picturePreview.item = null
        parent: Overlay.overlay
        x: 0
        y: 0
        width: Overlay.overlay ? Overlay.overlay.width : 800
        height: Overlay.overlay ? Overlay.overlay.height : 600
        modal: true
        focus: true
        padding: 0
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

        palette.windowText: "#f5f5f7"
        palette.buttonText: "#f5f5f7"
        palette.mid: "#b8bcc8"
        palette.highlight: AppTheme.accent
        palette.highlightedText: AppTheme.accentOn

        enter: Transition {
            enabled: !AppTheme.reducedMotion
            NumberAnimation { property: "opacity"; from: 0.0; to: 1.0; duration: 160; easing.type: Easing.OutCubic }
        }
        exit: Transition {
            enabled: !AppTheme.reducedMotion
            NumberAnimation { property: "opacity"; from: 1.0; to: 0.0; duration: 120; easing.type: Easing.InCubic }
        }

        Connections {
            target: AppIllustrator
            function onPicturesChanged() {
                if (picturePreview.opened && picturePreview.item) {
                    const id = picturePreview.item.id
                    const pics = AppIllustrator.pictures || []
                    let found = false
                    for (let i = 0; i < pics.length; ++i) {
                        if (pics[i] && pics[i].id === id) {
                            found = true
                            break
                        }
                    }
                    if (!found)
                        picturePreview.close()
                }
            }
        }

        background: Rectangle {
            color: Ui.tint("#000000", 0.86)
            TapHandler { onTapped: picturePreview.close() }
        }

        contentItem: Item {
            anchors.fill: parent
            TapHandler { onTapped: picturePreview.close() }

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 32
                spacing: 14

                RowLayout {
                    Layout.fillWidth: true
                    Label {
                        Layout.fillWidth: true
                        text: picturePreview.item && picturePreview.item.styleLabel
                              ? qsTr("%1 · %2").arg(tabRoot.placeLabel(Number(picturePreview.item.chapter) || 0)).arg(String(picturePreview.item.styleLabel))
                              : picturePreview.item ? tabRoot.placeLabel(Number(picturePreview.item.chapter) || 0) : ""
                        color: "white"
                        opacity: 0.85
                        font.pixelSize: 13
                    }
                    IconButton {
                        glyph: Icons.close
                        tone: "white"
                        tip: qsTr("Close (Esc)")
                        Accessible.role: Accessible.Button
                        onClicked: picturePreview.close()
                    }
                }
                Item {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Image {
                        id: fullPreviewImage
                        anchors.fill: parent
                        source: picturePreview.opened && picturePreview.item ? String(picturePreview.item.url || "") : ""
                        fillMode: Image.PreserveAspectFit
                        asynchronous: true
                        sourceSize.width: Math.max(256, Math.min(2048, Math.round(fullPreviewImage.width * (Screen.devicePixelRatio || 1))))
                        sourceSize.height: Math.max(256, Math.min(2048, Math.round(fullPreviewImage.height * (Screen.devicePixelRatio || 1))))
                        mipmap: true
                        smooth: true
                    }
                }
                Label {
                    Layout.fillWidth: true
                    Layout.maximumWidth: 720
                    Layout.alignment: Qt.AlignHCenter
                    visible: Boolean(picturePreview.item && picturePreview.item.caption)
                    text: picturePreview.item ? String(picturePreview.item.caption || "") : ""
                    color: "white"
                    font.pixelSize: 15
                    font.italic: true
                    font.family: "Literata"
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                }
                RowLayout {
                    Layout.alignment: Qt.AlignHCenter
                    spacing: 10
                    TextButton {
                        text: picturePreview.item ? qsTr("Go to %1").arg(tabRoot.placeLabel(Number(picturePreview.item.chapter) || 0)) : ""
                        visible: Boolean(picturePreview.item)
                        Accessible.role: Accessible.Button
                        onClicked: {
                            const target = picturePreview.item
                            picturePreview.close()
                            if (target)
                                tabRoot.jumpRequested(Number(target.chapter) || 0, Number(target.offset) || 0)
                        }
                    }
                    TextButton {
                        visible: Boolean(picturePreview.item)
                        enabled: AppIllustrator.available && AppIllustrator.budgetOk && !AppIllustrator.busy
                        text: qsTr("Another take")
                        Accessible.role: Accessible.Button
                        onClicked: {
                            const target = picturePreview.item
                            picturePreview.close()
                            if (target)
                                AppIllustrator.regenerate(Number(target.id) || 0)
                        }
                    }
                    TextButton {
                        visible: Boolean(picturePreview.item)
                        enabled: fullPreviewImage.status !== Image.Error
                        text: qsTr("Save a copy")
                        Accessible.role: Accessible.Button
                        onClicked: {
                            if (picturePreview.item)
                                AppIllustrator.chooseSaveCopy(Number(picturePreview.item.id) || 0)
                        }
                    }
                }
            }
        }
    }
}
