pragma ComponentBehavior: Bound

import ClothboundCore
import QtCore
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../components"

import "../components/Icons.js" as Icons
import "../components/Themes.js" as Themes
import "../components/Ui.js" as Ui

// Settings › Reading: how every book looks unless it has its own look
// (Appearance, A, while reading changes the same values for the open book).
ColumnLayout {
    id: page

    property var toastHost: null
    property var readingSettings: null

    spacing: 16

    Settings {
        id: fallbackReading
        location: AppRuntime.settingsUrl
        category: "reading"
        property string theme: "paper"
        property string font: "Literata"
        property real fontScale: 1.15
        property real lineHeight: 1.62
        property string margins: "normal"
        property bool justify: true
        property bool hyphenate: true
        property bool dropCap: true
        property string layout: "auto"
        property bool animate: true
        property bool pageTurnSound: true
        property bool publisher: false
        property bool pdfCrop: true
        property bool pdfOriginalColors: false
        property string pdfFit: "page"
    }

    readonly property var prefs: page.readingSettings ? page.readingSettings : fallbackReading
    property bool confirmingReset: false

    Timer {
        running: page.confirmingReset
        interval: 4000
        onTriggered: page.confirmingReset = false
    }

    readonly property bool pageTurnSoundOn: Boolean(page.prefs.pageTurnSound)
    readonly property var previewLook: Themes.palette(page.prefs.theme, AppTheme)
    readonly property var fonts: {
        const installed = Qt.fontFamilies()
        const wanted = ["Literata", "Noto Serif", "Charis SIL", "EB Garamond", "Crimson Pro", "Source Serif 4",
                        "C059", "Liberation Serif", "Merriweather", "Atkinson Hyperlegible", "iA Writer Quattro S",
                        "Adwaita Sans", "Noto Sans"]
        return wanted.filter(name => name === "Literata" || installed.indexOf(name) >= 0)
    }

    function showToast(message) {
        if (page.toastHost)
            page.toastHost.show(message)
    }

    function weightLabel(w) {
        if (w <= 325) return qsTr("Light (%1)").arg(w)
        if (w <= 425) return qsTr("Regular (%1)").arg(w)
        if (w <= 525) return qsTr("Medium (%1)").arg(w)
        if (w <= 625) return qsTr("Semibold (%1)").arg(w)
        return qsTr("Bold (%1)").arg(w)
    }

    function resetDefaults() {
        page.prefs.theme = "paper"
        page.prefs.font = "Literata"
        page.prefs.fontScale = 1.15
        page.prefs.lineHeight = 1.62
        page.prefs.margins = "normal"
        page.prefs.justify = true
        page.prefs.hyphenate = true
        page.prefs.dropCap = true
        page.prefs.layout = "auto"
        page.prefs.animate = true
        page.prefs.publisher = false
        page.prefs.pdfCrop = true
        page.prefs.pdfOriginalColors = false
        page.prefs.pdfFit = "page"
        page.prefs.pageTurnSound = true
        AppReader.fontWeight = 400
        AppReader.paragraphSpacing = 0.0
        page.showToast(qsTr("Reading settings reset to defaults"))
    }

    // Notice when the currently open book overrides default reading styles.
    SettingsCard {
        visible: AppReader.open && AppReader.bookAppearanceOverride
        RowLayout {
            Layout.fillWidth: true
            spacing: 12
            Glyph {
                Layout.preferredWidth: 16
                Layout.preferredHeight: 16
                path: Icons.infoCircle
                color: AppTheme.accentInk
            }
            Label {
                Layout.fillWidth: true
                text: qsTr("“%1” currently uses its own per-book look. Defaults below apply to all other books.").arg(AppReader.title)
                textFormat: Text.PlainText
                color: AppTheme.ink2
                font.pixelSize: 12
                wrapMode: Text.Wrap
                lineHeight: 1.35
            }
            TextButton {
                size: "compact"
                text: qsTr("Use defaults")
                onClicked: {
                    AppReader.clearBookAppearance()
                    page.showToast(qsTr("Using default reading style for this book"))
                }
            }
        }
    }

    SettingsCard {
        title: qsTr("Theme & preview")
        glyph: Icons.sun
        description: AppTheme.omarchyAvailable
                     ? qsTr("The page's colours. Match desktop wears your Omarchy theme.")
                     : qsTr("The page's colours. Match desktop follows your system theme.")

        // Live miniature reading page preview.
        Rectangle {
            id: previewBox
            Layout.fillWidth: true
            implicitHeight: previewCol.implicitHeight + 28
            radius: Ui.radius(10, AppTheme.radius)
            color: page.previewLook.bg
            border.width: 1
            border.color: page.previewLook.dark ? Qt.rgba(1, 1, 1, 0.10) : Qt.rgba(0, 0, 0, 0.10)
            clip: true

            readonly property int sideInset: page.prefs.margins === "narrow" ? 18
                                           : page.prefs.margins === "wide" ? 56 : 36
            readonly property string previewFamily: page.prefs.publisher || page.prefs.font === "publisher"
                                                  ? "Literata" : page.prefs.font
            readonly property int previewSize: Math.max(11, Math.min(20, Math.round(13 * page.prefs.fontScale)))
            readonly property real previewLineHeight: page.prefs.publisher ? 1.55 : page.prefs.lineHeight
            readonly property int previewWeight: page.prefs.publisher ? 400 : AppReader.fontWeight
            readonly property int previewAlign: !page.prefs.publisher && page.prefs.justify
                                              ? Text.AlignJustify : Text.AlignLeft
            readonly property int dropCapWeight: Math.min(700, Math.max(500, previewBox.previewWeight + 100))

            FontMetrics {
                id: previewBodyMetrics
                font.family: previewBox.previewFamily
                font.pixelSize: previewBox.previewSize
                font.weight: previewBox.previewWeight
            }

            readonly property real bodyCapHeight: {
                void previewBodyMetrics.ascent
                const h = previewBodyMetrics.tightBoundingRect("T").height
                return h > 0 ? h : previewBox.previewSize * 0.72
            }
            readonly property real bodyLineStep: Math.max(previewBox.previewSize, previewBodyMetrics.lineSpacing) * previewBox.previewLineHeight
            readonly property int dropCapPixelSize: {
                const targetCap = previewBox.bodyCapHeight + previewBox.bodyLineStep
                return Math.max(24, Math.round(targetCap * (previewBox.previewSize / previewBox.bodyCapHeight)))
            }

            FontMetrics {
                id: previewCapMetrics
                font.family: previewBox.previewFamily
                font.pixelSize: previewBox.dropCapPixelSize
                font.weight: previewBox.dropCapWeight
            }

            readonly property real dropCapGlyphHeight: {
                void previewCapMetrics.ascent
                const h = previewCapMetrics.tightBoundingRect("T").height
                return h > 0 ? h : previewBox.dropCapPixelSize * 0.72
            }

            ColumnLayout {
                id: previewCol
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.topMargin: 14
                anchors.leftMargin: previewBox.sideInset
                anchors.rightMargin: previewBox.sideInset
                spacing: page.prefs.publisher ? 6 : Math.round(6 + AppReader.paragraphSpacing * 10)

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 6
                    Label {
                        visible: !page.prefs.publisher && page.prefs.dropCap
                        Layout.alignment: Qt.AlignTop
                        Layout.topMargin: Math.round((previewBodyMetrics.ascent - previewBox.bodyCapHeight)
                                                     - (previewCapMetrics.ascent - previewBox.dropCapGlyphHeight))
                        Layout.preferredHeight: Math.ceil(previewCapMetrics.ascent + 2)
                        topPadding: 0
                        bottomPadding: 0
                        text: "T"
                        color: page.previewLook.accentInk || page.previewLook.link
                        font.family: previewBox.previewFamily
                        font.pixelSize: previewBox.dropCapPixelSize
                        font.weight: previewBox.dropCapWeight
                        verticalAlignment: Text.AlignTop
                    }
                    Label {
                        Layout.fillWidth: true
                        Layout.alignment: Qt.AlignTop
                        text: (!page.prefs.publisher && page.prefs.dropCap ? "he" : "The")
                              + qsTr(" book opens calm, clear, and set to your hand. Every line keeps a quiet, unhurried rhythm across the page.")
                        color: page.previewLook.fg
                        font.family: previewBox.previewFamily
                        font.pixelSize: previewBox.previewSize
                        font.weight: previewBox.previewWeight
                        lineHeight: previewBox.previewLineHeight
                        horizontalAlignment: previewBox.previewAlign
                        wrapMode: Text.Wrap
                    }
                }
                Label {
                    Layout.fillWidth: true
                    text: qsTr("Adjust the theme, typeface, spacing, or margins below to see the page respond right away.")
                    color: page.previewLook.muted
                    font.family: previewBox.previewFamily
                    font.pixelSize: Math.max(11, previewBox.previewSize - 1)
                    font.weight: previewBox.previewWeight
                    lineHeight: previewBox.previewLineHeight
                    horizontalAlignment: previewBox.previewAlign
                    wrapMode: Text.Wrap
                }
            }
        }

        Flow {
            Layout.fillWidth: true
            spacing: 10
            Repeater {
                model: Themes.order
                delegate: AbstractButton {
                    id: swatch
                    required property string modelData
                    readonly property var look: Themes.palette(swatch.modelData, AppTheme)
                    readonly property bool chosen: page.prefs.theme === swatch.modelData
                    width: 112
                    height: 74
                    hoverEnabled: true
                    focusPolicy: Qt.TabFocus
                    Accessible.role: Accessible.RadioButton
                    Accessible.name: swatch.modelData === "omarchy" ? qsTr("Match desktop") : Themes.name(swatch.modelData, AppTheme.omarchyAvailable)
                    Accessible.checked: swatch.chosen
                    HoverHandler { cursorShape: Qt.PointingHandCursor }
                    onClicked: page.prefs.theme = swatch.modelData
                    background: Rectangle {
                        radius: Ui.radius(10, AppTheme.radius)
                        color: swatch.look.bg
                        border.width: swatch.chosen ? 2 : 1
                        border.color: swatch.chosen ? AppTheme.accent
                                    : swatch.hovered ? Ui.tint(swatch.look.fg, 0.32)
                                    : Ui.tint(swatch.look.fg, 0.16)
                        Rectangle {
                            anchors.fill: parent
                            anchors.margins: -3
                            visible: swatch.visualFocus
                            radius: Ui.radius(13, AppTheme.radius)
                            color: "transparent"
                            border.width: 2
                            border.color: AppTheme.accent
                        }
                    }
                    contentItem: Item {
                        Rectangle {
                            visible: swatch.chosen
                            anchors.top: parent.top
                            anchors.right: parent.right
                            anchors.topMargin: 7
                            anchors.rightMargin: 7
                            width: 16
                            height: 16
                            radius: 8
                            color: AppTheme.accent
                            Glyph {
                                anchors.centerIn: parent
                                width: 10
                                height: 10
                                stroke: 2.5
                                path: Icons.check
                                color: AppTheme.accentOn
                            }
                        }
                        Column {
                            anchors.centerIn: parent
                            spacing: 4
                            Label {
                                anchors.horizontalCenter: parent.horizontalCenter
                                text: "Aa"
                                color: swatch.look.fg
                                font.family: "Literata"
                                font.pixelSize: 20
                            }
                            Label {
                                anchors.horizontalCenter: parent.horizontalCenter
                                text: swatch.modelData === "omarchy" ? qsTr("Match desktop") : Themes.name(swatch.modelData, AppTheme.omarchyAvailable)
                                color: Ui.tint(swatch.look.fg, 0.78)
                                font.pixelSize: 11
                                font.weight: swatch.chosen ? Font.DemiBold : Font.Normal
                            }
                        }
                    }
                }
            }
        }
    }

    SettingsCard {
        title: qsTr("Typography")
        glyph: Icons.bookOpen

        SettingsRow {
            title: qsTr("Use the book's own styles")
            description: qsTr("Follow the publisher's CSS for typeface, spacing, justification, and drop caps.")
            Switch {
                Accessible.name: qsTr("Use the book's own styles")
                checked: page.prefs.publisher
                onToggled: page.prefs.publisher = checked
            }
        }
        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: AppTheme.hairline }
        SettingsRow {
            enabled: !page.prefs.publisher
            title: qsTr("Typeface")
            ComboBox {
                width: 220
                Accessible.name: qsTr("Reading typeface")
                model: [qsTr("The book's own")].concat(page.fonts)
                currentIndex: page.prefs.font === "publisher"
                              ? 0 : Math.max(1, page.fonts.indexOf(page.prefs.font) + 1)
                onActivated: (index) => {
                    page.prefs.font = index === 0 ? "publisher" : page.fonts[index - 1]
                }
            }
        }
        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: AppTheme.hairline }
        SettingsRow {
            enabled: !page.prefs.publisher
            title: qsTr("Weight")
            description: page.weightLabel(AppReader.fontWeight)
            Slider {
                width: 220
                from: 300; to: 700; stepSize: 25
                Accessible.name: qsTr("Font weight")
                value: AppReader.fontWeight
                onMoved: AppReader.fontWeight = Math.round(value / 25) * 25
            }
        }
        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: AppTheme.hairline }
        SettingsRow {
            title: qsTr("Size")
            description: qsTr("%1%").arg(Math.round(page.prefs.fontScale * 100).toLocaleString(Qt.locale(), 'f', 0))
            Slider {
                width: 220
                from: 0.7; to: 2.0; stepSize: 0.05
                Accessible.name: qsTr("Font size")
                value: page.prefs.fontScale
                onMoved: page.prefs.fontScale = Math.round(value * 100) / 100
            }
        }
        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: AppTheme.hairline }
        SettingsRow {
            enabled: !page.prefs.publisher
            title: qsTr("Line spacing")
            description: Number(page.prefs.lineHeight).toLocaleString(Qt.locale(), 'f', 2)
            Slider {
                width: 220
                from: 1.2; to: 2.0; stepSize: 0.05
                Accessible.name: qsTr("Line spacing")
                value: page.prefs.lineHeight
                onMoved: page.prefs.lineHeight = Math.round(value * 100) / 100
            }
        }
        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: AppTheme.hairline }
        SettingsRow {
            enabled: !page.prefs.publisher
            title: qsTr("Paragraph spacing")
            description: qsTr("%1 em").arg(Number(AppReader.paragraphSpacing).toLocaleString(Qt.locale(), 'f', 1))
            Slider {
                width: 220
                from: 0.0; to: 1.2; stepSize: 0.1
                Accessible.name: qsTr("Paragraph spacing")
                value: AppReader.paragraphSpacing
                onMoved: AppReader.paragraphSpacing = Math.round(value * 10) / 10
            }
        }
        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: AppTheme.hairline }
        SettingsRow {
            title: qsTr("Margins")
            Segmented {
                model: [{ value: "narrow", label: qsTr("Narrow") },
                        { value: "normal", label: qsTr("Normal") },
                        { value: "wide", label: qsTr("Wide") }]
                current: page.prefs.margins
                onActivated: (value) => page.prefs.margins = value
            }
        }
        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: AppTheme.hairline }
        SettingsRow {
            enabled: !page.prefs.publisher
            title: qsTr("Justify")
            description: qsTr("Straight right edges, with hyphenation to keep spacing even.")
            Switch { Accessible.name: qsTr("Justify text"); checked: page.prefs.justify; onToggled: page.prefs.justify = checked }
        }
        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: AppTheme.hairline }
        SettingsRow {
            enabled: !page.prefs.publisher && page.prefs.justify
            title: qsTr("Hyphenate")
            description: page.prefs.justify
                         ? qsTr("Break long words across lines to avoid wide gaps.")
                         : qsTr("Applies when Justify is turned on.")
            Switch { Accessible.name: qsTr("Hyphenate words"); checked: page.prefs.hyphenate; onToggled: page.prefs.hyphenate = checked }
        }
        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: AppTheme.hairline }
        SettingsRow {
            enabled: !page.prefs.publisher
            title: qsTr("Drop caps")
            description: qsTr("A large initial opens each chapter.")
            Switch { Accessible.name: qsTr("Drop caps"); checked: page.prefs.dropCap; onToggled: page.prefs.dropCap = checked }
        }
    }

    SettingsCard {
        title: qsTr("Pages")
        glyph: Icons.page

        SettingsRow {
            title: qsTr("Layout")
            Segmented {
                model: [{ value: "auto", label: qsTr("Auto") }, { value: "single", label: qsTr("One page") },
                        { value: "double", label: qsTr("Two pages") }, { value: "scroll", label: qsTr("Scroll") }]
                current: page.prefs.layout
                onActivated: (value) => page.prefs.layout = value
            }
        }
        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: AppTheme.hairline }
        SettingsRow {
            title: qsTr("Animate page turns")
            description: AppTheme.reducedMotion
                         ? qsTr("Paused while Reduce motion is turned on in General.")
                         : qsTr("Smooth page-turn glide in paginated view.")
            Switch { Accessible.name: qsTr("Animate page turns"); checked: page.prefs.animate; onToggled: page.prefs.animate = checked }
        }
        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: AppTheme.hairline }
        SettingsRow {
            title: qsTr("Page-turn sound")
            description: qsTr("Subtle paper-flip sound when turning pages; pauses automatically while listening.")
            Switch {
                Accessible.name: qsTr("Page-turn sound")
                checked: page.pageTurnSoundOn
                onToggled: {
                    page.prefs.pageTurnSound = checked
                    if (checked)
                        AppReader.playPageTurn(1)
                }
            }
        }
    }

    SettingsCard {
        title: qsTr("PDFs")
        glyph: Icons.crop

        SettingsRow {
            title: qsTr("Default view mode")
            description: qsTr("How PDF pages fit the window when opened (0 Fit page, W Fit width, 1 Actual).")
            Segmented {
                compact: true
                model: [{ value: "page", label: qsTr("Fit page") },
                        { value: "width", label: qsTr("Fit width") },
                        { value: "actual", label: qsTr("Actual") }]
                current: page.prefs.pdfFit || "page"
                onActivated: (value) => page.prefs.pdfFit = value
            }
        }
        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: AppTheme.hairline }
        SettingsRow {
            title: qsTr("Crop white margins")
            description: qsTr("Trim empty outer borders on PDF pages so text fills more of the window.")
            Switch { Accessible.name: qsTr("Crop white margins"); checked: page.prefs.pdfCrop; onToggled: page.prefs.pdfCrop = checked }
        }
        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: AppTheme.hairline }
        SettingsRow {
            title: qsTr("Keep original colours")
            description: qsTr("Show PDF pages in their original colours even in dark reading themes.")
            Switch { Accessible.name: qsTr("Keep original colours"); checked: page.prefs.pdfOriginalColors; onToggled: page.prefs.pdfOriginalColors = checked }
        }
    }

    SettingsCard {
        SettingsRow {
            title: qsTr("Reset reading preferences")
            description: qsTr("Restore Paper theme, Literata typeface, normal margins, and default layout.")
            TextButton {
                size: "compact"
                text: page.confirmingReset ? qsTr("Reset defaults?") : qsTr("Reset defaults")
                onClicked: {
                    if (!page.confirmingReset) {
                        page.confirmingReset = true
                        return
                    }
                    page.confirmingReset = false
                    page.resetDefaults()
                }
            }
        }
    }
}
