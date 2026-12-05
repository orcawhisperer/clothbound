pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ClothboundCore
import "../components"

import "../components/Icons.js" as Icons
import "../components/Themes.js" as Themes
import "../components/Ui.js" as Ui

// How the page looks: theme, typeface, size, weight, spacing, margins, layout,
// and per-book overrides. Every change shows at once on the page beside it.
SidePanel {
    id: panel

    persistKey: "appearanceWidth"
    title: qsTr("Appearance")

    Accessible.role: Accessible.Pane
    Accessible.name: qsTr("Appearance settings")

    property var settings
    property bool pdf: false
    property var pdfSurface: null
    property bool bookOverride: false

    signal settingChanged(string key, var value)
    signal pdfFitChosen(string mode)
    signal bookOverrideToggled(bool enabled)

    function update(key, value) {
        panel.settingChanged(key, value)
    }

    // Reading faces that are installed, plus the bundled Literata and the
    // book's own.
    readonly property var fonts: {
        const installed = Qt.fontFamilies()
        const wanted = ["Literata", "Noto Serif", "Charis SIL", "EB Garamond", "Crimson Pro", "Source Serif 4",
                        "C059", "Liberation Serif", "Merriweather", "Atkinson Hyperlegible", "iA Writer Quattro S",
                        "Adwaita Sans", "Noto Sans"]
        return wanted.filter(name => name === "Literata" || installed.indexOf(name) >= 0)
    }

    readonly property color fgColor: panel.look ? panel.look.fg : panel.palette.windowText
    readonly property color mutedColor: panel.look ? panel.look.muted : panel.palette.mid
    readonly property color linkColor: panel.look ? panel.look.link : panel.palette.link
    readonly property color lineColor: panel.look ? panel.look.line : panel.palette.dark

    component Heading: Label {
        color: panel.mutedColor
        font.pixelSize: 11
        font.weight: Font.DemiBold
        font.letterSpacing: 0.22
        Layout.topMargin: 12
    }

    component Choice: AbstractButton {
        id: choice
        property bool selected: false
        Layout.fillWidth: true
        implicitHeight: 30
        hoverEnabled: true
        focusPolicy: Qt.TabFocus
        Accessible.role: Accessible.RadioButton
        Accessible.name: choice.text
        Accessible.checked: choice.selected
        scale: choice.pressed && !AppTheme.reducedMotion ? 0.98 : 1.0
        Behavior on scale {
            enabled: !AppTheme.reducedMotion
            NumberAnimation { duration: 100; easing.type: Easing.OutCubic }
        }
        background: Rectangle {
            radius: Ui.radius(7, AppTheme.radius)
            color: choice.selected ? Ui.tint(panel.linkColor, 0.18)
                 : choice.hovered ? Ui.tint(panel.fgColor, 0.08) : Ui.tint(panel.fgColor, 0.04)
            Behavior on color {
                enabled: !AppTheme.reducedMotion
                ColorAnimation { duration: 130; easing.type: Easing.OutCubic }
            }
            border.width: choice.selected ? 1.5 : 0
            border.color: panel.linkColor
            Rectangle {
                anchors.fill: parent
                anchors.margins: -3
                visible: choice.visualFocus
                radius: Ui.radius(10, AppTheme.radius)
                color: "transparent"
                border.width: 2
                border.color: panel.linkColor
            }
        }
        contentItem: Label {
            text: choice.text
            color: panel.fgColor
            font.pixelSize: 13
            font.weight: choice.selected ? Font.Medium : Font.Normal
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
        }
    }

    component Toggle: RowLayout {
        id: toggle
        property alias text: toggleLabel.text
        property alias checked: toggleSwitch.checked
        signal toggled(bool on)
        Layout.fillWidth: true
        spacing: 12
        Label {
            id: toggleLabel
            Layout.fillWidth: true
            color: panel.fgColor
            font.pixelSize: 13
            wrapMode: Text.Wrap
        }
        Switch {
            id: toggleSwitch
            focusPolicy: Qt.TabFocus
            Accessible.role: Accessible.CheckBox
            Accessible.name: toggleLabel.text
            Accessible.checked: toggleSwitch.checked
            onToggled: toggle.toggled(toggleSwitch.checked)
        }
    }

    Flickable {
        anchors.fill: parent
        contentHeight: content.implicitHeight + 36
        boundsBehavior: Flickable.StopAtBounds
        clip: true
        ScrollBar.vertical: ScrollBar {}

        ColumnLayout {
            id: content
            x: 18
            y: 6
            width: panel.width - 36
            spacing: 8

            Heading { Layout.topMargin: 6; text: qsTr("Theme") }
            // 2 × 2 reading theme swatch grid (09_design_language:562-567).
            GridLayout {
                Layout.fillWidth: true
                columns: 2
                columnSpacing: 10
                rowSpacing: 10
                Repeater {
                    model: ["paper", "sepia", "dusk", "night"]
                    delegate: AbstractButton {
                        id: swatch
                        required property string modelData
                        readonly property var colors: Themes.palette(swatch.modelData, AppTheme)
                        readonly property bool selected: panel.settings ? panel.settings.theme === swatch.modelData : false
                        Layout.fillWidth: true
                        implicitHeight: 92
                        hoverEnabled: true
                        focusPolicy: Qt.TabFocus
                        Accessible.role: Accessible.RadioButton
                        Accessible.name: Themes.name(swatch.modelData, AppTheme.omarchyAvailable)
                        Accessible.checked: swatch.selected
                        onClicked: panel.update("theme", swatch.modelData)
                        scale: swatch.pressed && !AppTheme.reducedMotion ? 0.975 : 1.0
                        Behavior on scale {
                            enabled: !AppTheme.reducedMotion
                            NumberAnimation { duration: 110; easing.type: Easing.OutCubic }
                        }
                        background: Rectangle {
                            radius: Ui.radius(10, AppTheme.radius)
                            color: swatch.colors.bg
                            border.width: swatch.selected ? 2 : 1
                            border.color: swatch.selected ? panel.linkColor
                                        : swatch.hovered ? (swatch.colors.dark ? Qt.rgba(1, 1, 1, 0.24) : Qt.rgba(0, 0, 0, 0.24))
                                        : (swatch.colors.dark ? Qt.rgba(1, 1, 1, 0.10) : Qt.rgba(0, 0, 0, 0.10))
                            Behavior on border.color {
                                enabled: !AppTheme.reducedMotion
                                ColorAnimation { duration: 140; easing.type: Easing.OutCubic }
                            }
                            Rectangle {
                                anchors.fill: parent
                                anchors.margins: -3
                                visible: swatch.visualFocus
                                radius: Ui.radius(13, AppTheme.radius)
                                color: "transparent"
                                border.width: 2
                                border.color: panel.linkColor
                            }
                        }
                        contentItem: Item {
                            Label {
                                anchors.left: parent.left
                                anchors.top: parent.top
                                anchors.leftMargin: 12
                                anchors.topMargin: 8
                                text: "Aa"
                                color: swatch.colors.fg
                                font.family: "Literata"
                                font.pixelSize: 28
                            }
                            Label {
                                anchors.left: parent.left
                                anchors.bottom: parent.bottom
                                anchors.leftMargin: 12
                                anchors.bottomMargin: 10
                                text: Themes.name(swatch.modelData, AppTheme.omarchyAvailable)
                                color: swatch.colors.fg
                                font.pixelSize: 13
                                font.weight: Font.DemiBold
                            }
                        }
                    }
                }
            }

            // 5th reading theme: follow the live desktop / Omarchy theme.
            AbstractButton {
                id: omarchySwatch
                readonly property var colors: Themes.palette("omarchy", AppTheme)
                readonly property bool selected: panel.settings ? panel.settings.theme === "omarchy" : false
                readonly property string swatchLabel: AppTheme.omarchyAvailable
                                                    ? qsTr("Match desktop (Omarchy)")
                                                    : qsTr("Match desktop")
                Layout.fillWidth: true
                implicitHeight: 38
                hoverEnabled: true
                focusPolicy: Qt.TabFocus
                Accessible.role: Accessible.RadioButton
                Accessible.name: omarchySwatch.swatchLabel
                Accessible.checked: omarchySwatch.selected
                onClicked: panel.update("theme", "omarchy")
                scale: omarchySwatch.pressed && !AppTheme.reducedMotion ? 0.985 : 1.0
                Behavior on scale {
                    enabled: !AppTheme.reducedMotion
                    NumberAnimation { duration: 110; easing.type: Easing.OutCubic }
                }
                background: Rectangle {
                    radius: Ui.radius(8, AppTheme.radius)
                    color: omarchySwatch.colors.bg
                    border.width: omarchySwatch.selected ? 2 : 1
                    border.color: omarchySwatch.selected ? panel.linkColor
                                : omarchySwatch.hovered ? (omarchySwatch.colors.dark ? Qt.rgba(1, 1, 1, 0.24) : Qt.rgba(0, 0, 0, 0.24))
                                : (omarchySwatch.colors.dark ? Qt.rgba(1, 1, 1, 0.10) : Qt.rgba(0, 0, 0, 0.10))
                    Behavior on border.color {
                        enabled: !AppTheme.reducedMotion
                        ColorAnimation { duration: 140; easing.type: Easing.OutCubic }
                    }
                    Rectangle {
                        anchors.fill: parent
                        anchors.margins: -3
                        visible: omarchySwatch.visualFocus
                        radius: Ui.radius(11, AppTheme.radius)
                        color: "transparent"
                        border.width: 2
                        border.color: panel.linkColor
                    }
                }
                contentItem: RowLayout {
                    spacing: 10
                    Label {
                        Layout.leftMargin: 12
                        text: "Aa"
                        color: omarchySwatch.colors.fg
                        font.family: "Literata"
                        font.pixelSize: 16
                    }
                    Label {
                        Layout.fillWidth: true
                        text: omarchySwatch.swatchLabel
                        color: omarchySwatch.colors.fg
                        font.pixelSize: 12
                        font.weight: Font.DemiBold
                        elide: Text.ElideRight
                    }
                    Rectangle {
                        Layout.rightMargin: 12
                        Layout.preferredWidth: 8
                        Layout.preferredHeight: 8
                        radius: 4
                        color: AppTheme.accent
                    }
                }
            }

            Heading {
                visible: !panel.pdf
                opacity: (panel.settings && panel.settings.publisher) ? 0.45 : 1
                text: qsTr("Typeface")
            }
            GridLayout {
                visible: !panel.pdf
                enabled: !(panel.settings && panel.settings.publisher)
                opacity: (panel.settings && panel.settings.publisher) ? 0.45 : 1
                Layout.fillWidth: true
                columns: 2
                columnSpacing: 8
                rowSpacing: 6
                Choice {
                    text: qsTr("Book's own")
                    selected: panel.settings ? panel.settings.font === "publisher" : false
                    onClicked: panel.update("font", "publisher")
                }
                Repeater {
                    model: panel.fonts
                    delegate: Choice {
                        id: fontChoice
                        required property string modelData
                        text: fontChoice.modelData
                        font.family: fontChoice.modelData
                        selected: panel.settings ? panel.settings.font === fontChoice.modelData : false
                        onClicked: panel.update("font", fontChoice.modelData)
                        contentItem: Label {
                            text: fontChoice.modelData
                            font.family: fontChoice.modelData
                            font.pixelSize: 13
                            color: panel.fgColor
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                            elide: Text.ElideRight
                        }
                    }
                }
            }

            Heading { visible: panel.pdf; text: qsTr("Fit") }
            Segmented {
                visible: panel.pdf
                Layout.fillWidth: true
                compact: true
                Accessible.role: Accessible.Grouping
                Accessible.name: qsTr("PDF page fit")
                model: [{ value: "page", label: qsTr("Fit page") },
                        { value: "width", label: qsTr("Fit width") },
                        { value: "actual", label: qsTr("Actual") }]
                current: panel.pdfSurface ? panel.pdfSurface.fitMode : ((panel.settings && panel.settings.pdfFit) || "page")
                onActivated: (value) => panel.pdfFitChosen(value)
            }

            Heading { visible: panel.pdf; text: qsTr("Zoom") }
            RowLayout {
                visible: panel.pdf && panel.pdfSurface !== null
                Layout.fillWidth: true
                spacing: 8
                IconButton {
                    look: panel.look
                    glyph: Icons.zoomOut
                    tip: qsTr("Smaller (−)")
                    onClicked: if (panel.pdfSurface) panel.pdfSurface.nudgeZoom(1 / 1.15)
                }
                Slider {
                    id: pdfZoomSlider
                    Layout.fillWidth: true
                    from: 0.5
                    to: 4.0
                    stepSize: 0.05
                    value: panel.pdfSurface ? panel.pdfSurface.effectiveZoom : 1.0
                    focusPolicy: Qt.TabFocus
                    Accessible.role: Accessible.Slider
                    Accessible.name: qsTr("PDF zoom")
                    onMoved: if (panel.pdfSurface) panel.pdfSurface.setCustomZoom(pdfZoomSlider.value)
                }
                IconButton {
                    look: panel.look
                    glyph: Icons.zoomIn
                    tip: qsTr("Larger (+)")
                    onClicked: if (panel.pdfSurface) panel.pdfSurface.nudgeZoom(1.15)
                }
                Label {
                    Layout.preferredWidth: 42
                    horizontalAlignment: Text.AlignRight
                    text: Math.round((panel.pdfSurface ? panel.pdfSurface.effectiveZoom : 1.0) * 100).toLocaleString(Qt.locale(), 'f', 0) + "%"
                    color: panel.mutedColor
                    font.pixelSize: 12
                    font.features: ({ "tnum": 1 })
                }
            }

            Heading { visible: !panel.pdf; text: qsTr("Size") }
            RowLayout {
                visible: !panel.pdf
                Layout.fillWidth: true
                spacing: 8
                IconButton {
                    look: panel.look
                    tip: qsTr("Smaller (−)")
                    contentItem: Label { text: "A"; font.family: "Literata"; font.pixelSize: 12; color: panel.fgColor; horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter }
                    onClicked: panel.update("fontScale", Math.max(0.7, Math.round(((panel.settings ? panel.settings.fontScale : 1.15) - 0.05) * 100) / 100))
                }
                Slider {
                    id: fontSizeSlider
                    Layout.fillWidth: true
                    from: 0.7
                    to: 2.0
                    stepSize: 0.05
                    value: panel.settings ? panel.settings.fontScale : 1.15
                    focusPolicy: Qt.TabFocus
                    Accessible.role: Accessible.Slider
                    Accessible.name: qsTr("Text size")
                    onMoved: panel.update("fontScale", Math.round(fontSizeSlider.value * 100) / 100)
                }
                IconButton {
                    look: panel.look
                    tip: qsTr("Larger (+)")
                    contentItem: Label { text: "A"; font.family: "Literata"; font.pixelSize: 19; color: panel.fgColor; horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter }
                    onClicked: panel.update("fontScale", Math.min(2.0, Math.round(((panel.settings ? panel.settings.fontScale : 1.15) + 0.05) * 100) / 100))
                }
                Label {
                    Layout.preferredWidth: 42
                    horizontalAlignment: Text.AlignRight
                    text: Math.round((panel.settings ? panel.settings.fontScale : 1.15) * 100).toLocaleString(Qt.locale(), 'f', 0) + "%"
                    color: panel.mutedColor
                    font.pixelSize: 12
                    font.features: ({ "tnum": 1 })
                }
            }

            Heading {
                visible: !panel.pdf
                opacity: (panel.settings && panel.settings.publisher) ? 0.45 : 1
                text: qsTr("Font weight")
            }
            RowLayout {
                visible: !panel.pdf
                enabled: !(panel.settings && panel.settings.publisher)
                opacity: (panel.settings && panel.settings.publisher) ? 0.45 : 1
                Layout.fillWidth: true
                spacing: 10
                Slider {
                    id: fontWeightSlider
                    Layout.fillWidth: true
                    from: 300
                    to: 700
                    stepSize: 25
                    value: panel.settings ? panel.settings.fontWeight : 400
                    focusPolicy: Qt.TabFocus
                    Accessible.role: Accessible.Slider
                    Accessible.name: qsTr("Font weight")
                    onMoved: panel.update("fontWeight", Math.round(fontWeightSlider.value))
                }
                Label {
                    Layout.preferredWidth: 42
                    horizontalAlignment: Text.AlignRight
                    text: Number(panel.settings ? panel.settings.fontWeight : 400).toLocaleString(Qt.locale(), 'f', 0)
                    color: panel.mutedColor
                    font.pixelSize: 12
                    font.features: ({ "tnum": 1 })
                }
            }

            Heading {
                visible: !panel.pdf
                opacity: (panel.settings && panel.settings.publisher) ? 0.45 : 1
                text: qsTr("Line spacing")
            }
            RowLayout {
                visible: !panel.pdf
                enabled: !(panel.settings && panel.settings.publisher)
                opacity: (panel.settings && panel.settings.publisher) ? 0.45 : 1
                Layout.fillWidth: true
                spacing: 10
                Slider {
                    id: lineSpacingSlider
                    Layout.fillWidth: true
                    from: 1.2
                    to: 2.0
                    stepSize: 0.05
                    value: panel.settings ? panel.settings.lineHeight : 1.62
                    focusPolicy: Qt.TabFocus
                    Accessible.role: Accessible.Slider
                    Accessible.name: qsTr("Line spacing")
                    onMoved: panel.update("lineHeight", Math.round(lineSpacingSlider.value * 100) / 100)
                }
                Label {
                    Layout.preferredWidth: 42
                    horizontalAlignment: Text.AlignRight
                    text: Number(panel.settings ? panel.settings.lineHeight : 1.62).toLocaleString(Qt.locale(), 'f', 2)
                    color: panel.mutedColor
                    font.pixelSize: 12
                    font.features: ({ "tnum": 1 })
                }
            }

            Heading {
                visible: !panel.pdf
                opacity: (panel.settings && panel.settings.publisher) ? 0.45 : 1
                text: qsTr("Paragraph spacing")
            }
            RowLayout {
                visible: !panel.pdf
                enabled: !(panel.settings && panel.settings.publisher)
                opacity: (panel.settings && panel.settings.publisher) ? 0.45 : 1
                Layout.fillWidth: true
                spacing: 10
                Slider {
                    id: paragraphSpacingSlider
                    Layout.fillWidth: true
                    from: 0.0
                    to: 1.2
                    stepSize: 0.1
                    value: panel.settings ? panel.settings.paragraphSpacing : 0.0
                    focusPolicy: Qt.TabFocus
                    Accessible.role: Accessible.Slider
                    Accessible.name: qsTr("Paragraph spacing")
                    onMoved: panel.update("paragraphSpacing", Math.round(paragraphSpacingSlider.value * 100) / 100)
                }
                Label {
                    Layout.preferredWidth: 42
                    horizontalAlignment: Text.AlignRight
                    text: Number(panel.settings ? panel.settings.paragraphSpacing : 0.0).toLocaleString(Qt.locale(), 'f', 1) + " em"
                    color: panel.mutedColor
                    font.pixelSize: 12
                    font.features: ({ "tnum": 1 })
                }
            }

            Heading { visible: !panel.pdf; text: qsTr("Margins") }
            Segmented {
                visible: !panel.pdf
                Layout.fillWidth: true
                compact: true
                Accessible.role: Accessible.Grouping
                Accessible.name: qsTr("Margins")
                model: [{ value: "narrow", label: qsTr("Narrow") },
                        { value: "normal", label: qsTr("Normal") },
                        { value: "wide", label: qsTr("Wide") }]
                current: panel.settings ? panel.settings.margins : "normal"
                onActivated: (value) => panel.update("margins", value)
            }

            Heading { text: qsTr("Layout") }
            Segmented {
                Layout.fillWidth: true
                compact: true
                Accessible.role: Accessible.Grouping
                Accessible.name: qsTr("Page layout")
                model: [{ value: "auto", label: qsTr("Auto") },
                        { value: "single", label: qsTr("One page") },
                        { value: "double", label: qsTr("Two pages") },
                        { value: "scroll", label: qsTr("Scroll") }]
                current: panel.settings ? panel.settings.layout : "auto"
                onActivated: (value) => panel.update("layout", value)
            }

            Item { Layout.preferredHeight: 6 }
            Toggle {
                visible: panel.pdf
                text: qsTr("Trim margins")
                checked: panel.settings ? !!panel.settings.pdfCrop : true
                onToggled: (on) => panel.update("pdfCrop", on)
            }
            Toggle {
                visible: panel.pdf
                text: qsTr("Original page colors")
                checked: panel.settings ? !!panel.settings.pdfOriginalColors : false
                onToggled: (on) => panel.update("pdfOriginalColors", on)
            }
            Label {
                visible: panel.pdf
                Layout.fillWidth: true
                text: qsTr("Shows PDF pages with their original ink and paper instead of recoloring them to the reading theme.")
                color: panel.mutedColor
                font.pixelSize: 12
                wrapMode: Text.Wrap
            }
            Toggle {
                visible: !panel.pdf
                enabled: !(panel.settings && panel.settings.publisher)
                opacity: enabled ? 1 : 0.45
                text: qsTr("Justify text")
                checked: panel.settings ? !!panel.settings.justify : true
                onToggled: (on) => panel.update("justify", on)
            }
            Toggle {
                visible: !panel.pdf
                enabled: !(panel.settings && panel.settings.publisher) && !!(panel.settings && panel.settings.justify)
                opacity: enabled ? 1 : 0.45
                text: qsTr("Hyphenate")
                checked: panel.settings ? !!panel.settings.hyphenate : true
                onToggled: (on) => panel.update("hyphenate", on)
            }
            Toggle {
                visible: !panel.pdf
                enabled: !(panel.settings && panel.settings.publisher)
                opacity: enabled ? 1 : 0.45
                text: qsTr("Drop caps")
                checked: panel.settings ? !!panel.settings.dropCap : true
                onToggled: (on) => panel.update("dropCap", on)
            }
            Toggle {
                visible: !panel.pdf
                text: qsTr("Animate page turns")
                checked: panel.settings ? !!panel.settings.animate : true
                onToggled: (on) => panel.update("animate", on)
            }
            Toggle {
                id: pageTurnSoundToggle
                text: qsTr("Page-turn sound")
                checked: panel.settings && panel.settings.pageTurnSound !== undefined ? !!panel.settings.pageTurnSound : true
                onToggled: (on) => {
                    panel.update("pageTurnSound", on)
                    if (on)
                        AppReader.playPageTurn(1)
                }
            }
            Toggle {
                visible: !panel.pdf
                text: qsTr("Use the book's own styles")
                checked: panel.settings ? !!panel.settings.publisher : false
                onToggled: (on) => panel.update("publisher", on)
            }
            Label {
                visible: !panel.pdf
                Layout.fillWidth: true
                text: qsTr("Keeps the publisher's fonts, spacing, and layout; only the colors follow the theme.")
                color: panel.mutedColor
                font.pixelSize: 12
                wrapMode: Text.Wrap
            }
            Rectangle {
                Layout.fillWidth: true
                Layout.topMargin: 6
                Layout.bottomMargin: 2
                Layout.preferredHeight: 1
                color: panel.lineColor
            }
            Toggle {
                text: qsTr("Custom settings for this book")
                checked: panel.bookOverride
                onToggled: (on) => panel.bookOverrideToggled(on)
            }
            Label {
                Layout.fillWidth: true
                text: qsTr("Keeps separate appearance settings for this book without changing your defaults.")
                color: panel.mutedColor
                font.pixelSize: 12
                wrapMode: Text.Wrap
            }
        }
    }
}
