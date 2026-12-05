pragma ComponentBehavior: Bound

import ClothboundCore
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../components"

import "../components/Icons.js" as Icons
import "../components/Ui.js" as Ui

// Calm modal sheet for online-to-offline URL ingestion (Ctrl+Shift+U):
// pastes or accepts web articles (saved offline as EPUB), arXiv papers
// (PDF + Atom metadata), direct EPUB/PDF links, and browser-captured
// clothbound://add deep links (always requiring explicit confirmation).
FocusScope {
    id: sheet

    property bool open: false
    property int initialCollectionId: 0
    property bool autoCloseOnSuccess: false
    property bool fromBrowser: false
    property var toastHost: null

    // Internal UI state
    property int selectedCollectionId: 0
    property string clipboardHintUrl: ""
    property string errorMessage: ""
    property int importedBookId: 0
    property string importedTitle: ""
    property string importedKind: ""
    property bool bookmarkletOpen: false
    property bool bookmarkletCopied: false

    readonly property string bookmarkletUrl: "javascript:(function(){location.href='clothbound://add?url='+encodeURIComponent(location.href);})();"
    readonly property bool busy: AppWebImporter.busy
    readonly property string statusText: AppWebImporter.statusText
    readonly property real importProgress: AppWebImporter.progress
    readonly property bool succeeded: sheet.importedBookId > 0 && !sheet.busy
    readonly property string trimmedUrl: urlField.text.trim()
    readonly property string detectedKind: sheet.detectKind(sheet.trimmedUrl)
    readonly property string detectedArxivId: sheet.detectedKind === "arxiv" ? sheet.extractArxivId(sheet.trimmedUrl) : ""

    readonly property var collectionOptions: {
        const list = [{ id: 0, name: qsTr("Library only") }]
        const cols = AppLibrary.collections || []
        for (let i = 0; i < cols.length; ++i)
            list.push({ id: cols[i].id, name: cols[i].name })
        return list
    }

    signal imported(int bookId, string title, string kind)
    signal openBookRequested(int bookId)
    signal closed()

    Timer {
        id: copiedResetTimer
        interval: 2200
        onTriggered: sheet.bookmarkletCopied = false
    }

    function detectKind(raw) {
        if (!raw || raw === "")
            return ""
        return AppWebImporter.detectUrlKind(raw)
    }

    function extractArxivId(raw) {
        if (!raw || raw === "")
            return ""
        return AppWebImporter.parseArxivId(raw)
    }

    function detectionBadgeText(kind) {
        if (kind === "arxiv")
            return sheet.detectedArxivId !== ""
                   ? qsTr("arXiv paper (%1) · PDF + metadata").arg(sheet.detectedArxivId)
                   : qsTr("arXiv paper · PDF + metadata")
        if (kind === "article")
            return qsTr("Web article · saves offline as EPUB")
        if (kind === "epub")
            return qsTr("EPUB book")
        if (kind === "pdf")
            return qsTr("PDF document")
        return ""
    }

    function detectionBadgeGlyph(kind) {
        if (kind === "arxiv")
            return Icons.page
        if (kind === "epub")
            return Icons.book
        if (kind === "pdf")
            return Icons.page
        return Icons.article
    }

    function refreshClipboardHint() {
        sheet.clipboardHintUrl = AppWebImporter.clipboardUrl()
    }

    function syncCollectionIndex(targetId) {
        let idx = 0
        for (let i = 0; i < sheet.collectionOptions.length; ++i) {
            if (sheet.collectionOptions[i].id === targetId) {
                idx = i
                break
            }
        }
        sheet.selectedCollectionId = sheet.collectionOptions[idx].id
        collectionCombo.currentIndex = idx
    }

    function show(initialUrl, collectionId) {
        sheet.fromBrowser = false
        sheet.errorMessage = ""
        sheet.importedBookId = 0
        sheet.importedTitle = ""
        sheet.importedKind = ""
        sheet.bookmarkletCopied = false
        urlField.text = initialUrl ? String(initialUrl) : ""

        let colId = 0
        if (typeof collectionId === "number" && collectionId >= 0) {
            colId = collectionId
        } else if (sheet.initialCollectionId > 0) {
            colId = sheet.initialCollectionId
        } else if (AppLibrary.works.collectionId > 0) {
            colId = AppLibrary.works.collectionId
        }
        sheet.syncCollectionIndex(colId)
        sheet.refreshClipboardHint()

        sheet.open = true
        urlField.forceActiveFocus()
        if (urlField.text !== "")
            urlField.selectAll()
    }

    // Browser deep-link confirmation entry point: pre-fills the URL and shows
    // the browser-capture banner, NEVER auto-importing until user confirms.
    function showFromBrowser(initialUrl, collectionId) {
        sheet.show(initialUrl, collectionId)
        sheet.fromBrowser = true
        sheet.bookmarkletOpen = false
    }

    function resetForAnother() {
        sheet.fromBrowser = false
        sheet.errorMessage = ""
        sheet.importedBookId = 0
        sheet.importedTitle = ""
        sheet.importedKind = ""
        urlField.text = ""
        sheet.refreshClipboardHint()
        urlField.forceActiveFocus()
    }

    function close() {
        if (!sheet.open)
            return
        if (sheet.busy)
            AppWebImporter.cancel()
        sheet.fromBrowser = false
        sheet.open = false
        sheet.closed()
    }

    function submit() {
        if (sheet.busy || sheet.detectedKind === "")
            return
        sheet.errorMessage = ""
        sheet.importedBookId = 0
        sheet.importedTitle = ""
        sheet.importedKind = ""
        AppWebImporter.importUrl(sheet.trimmedUrl, sheet.selectedCollectionId)
    }

    anchors.fill: parent
    z: 17
    Accessible.role: Accessible.Dialog
    Accessible.name: qsTr("Add from URL")

    property real reveal: sheet.open ? 1 : 0
    Behavior on reveal {
        NumberAnimation {
            duration: AppTheme.reducedMotion ? 110 : (sheet.open ? 230 : 165)
            easing.type: sheet.open ? Easing.OutCubic : Easing.InCubic
        }
    }
    visible: sheet.reveal > 0.005
    opacity: sheet.reveal

    Keys.onShortcutOverride: (event) => {
        if (sheet.open && sheet.busy && event.key === Qt.Key_Escape)
            event.accepted = true
    }
    Keys.onEscapePressed: {
        if (sheet.busy)
            AppWebImporter.cancel()
        else
            sheet.close()
    }

    Connections {
        target: AppWebImporter
        function onFinished(bookId, title, kind, sourceUrl) {
            if (!sheet.open)
                return
            sheet.errorMessage = ""
            sheet.importedBookId = bookId
            sheet.importedTitle = title
            sheet.importedKind = kind
            sheet.imported(bookId, title, kind)
            if (sheet.autoCloseOnSuccess) {
                sheet.open = false
                sheet.closed()
            } else {
                openNowBtn.forceActiveFocus()
            }
        }
        function onFailed(error) {
            if (!sheet.open)
                return
            sheet.errorMessage = error || qsTr("Could not import this link.")
            urlField.forceActiveFocus()
        }
        function onCancelled() {
            if (!sheet.open)
                return
            sheet.errorMessage = ""
            urlField.forceActiveFocus()
        }
    }

    // Dimmed backdrop; stays open on accidental outside click while actively downloading.
    Rectangle {
        anchors.fill: parent
        color: AppTheme.scrim
        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.AllButtons
            onClicked: if (!sheet.busy) sheet.close()
            onWheel: (wheel) => wheel.accepted = true
        }
    }

    Rectangle {
        id: card
        anchors.centerIn: parent
        anchors.verticalCenterOffset: AppTheme.reducedMotion ? 0 : Math.round((1 - sheet.reveal) * 10)
        width: Math.min(540, sheet.width - 48)
        height: Math.min(sheet.height - 64, contentCol.implicitHeight + 48)
        radius: Ui.radius(14, AppTheme.radius)
        color: AppTheme.raised
        border.width: 1
        border.color: Ui.tint(AppTheme.ink1, AppTheme.light ? 0.12 : 0.09)
        scale: AppTheme.reducedMotion ? 1.0 : (0.965 + 0.035 * sheet.reveal)

        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.AllButtons
            onWheel: (wheel) => wheel.accepted = true
        }

        Rectangle {
            z: -1
            anchors.fill: parent
            anchors.topMargin: 14
            anchors.margins: -6
            radius: card.radius > 0 ? card.radius + 6 : 0
            color: sheet.palette.shadow
            opacity: 0.5
        }

        ColumnLayout {
            id: contentCol
            anchors.fill: parent
            anchors.margins: 24
            spacing: 14

            // Header
            RowLayout {
                Layout.fillWidth: true
                spacing: 10

                Glyph {
                    Layout.preferredWidth: 20
                    Layout.preferredHeight: 20
                    path: Icons.globe
                    color: AppTheme.accentInk
                }
                Label {
                    Layout.fillWidth: true
                    text: qsTr("Add from URL")
                    color: AppTheme.ink1
                    font.family: "Literata"
                    font.pixelSize: 20
                    font.weight: Font.Medium
                }
                KeyHint {
                    text: "Ctrl Shift U"
                }
                IconButton {
                    glyph: Icons.close
                    tip: sheet.busy ? qsTr("Cancel and close (Esc)") : qsTr("Close (Esc)")
                    onClicked: sheet.close()
                }
            }

            // Explicit confirmation banner when opened from a browser deep link.
            Rectangle {
                visible: sheet.fromBrowser && !sheet.busy && !sheet.succeeded
                Layout.fillWidth: true
                implicitHeight: browserBannerRow.implicitHeight + 20
                radius: Ui.radius(10, AppTheme.radius)
                color: AppTheme.accentSoft
                border.width: 1
                border.color: Ui.tint(AppTheme.accent, 0.32)
                Accessible.role: Accessible.AlertMessage
                Accessible.name: qsTr("Captured from browser — confirm to save offline")

                RowLayout {
                    id: browserBannerRow
                    anchors.fill: parent
                    anchors.margins: 10
                    spacing: 10
                    Glyph {
                        Layout.preferredWidth: 16
                        Layout.preferredHeight: 16
                        Layout.alignment: Qt.AlignTop
                        path: Icons.shieldCheck
                        color: AppTheme.accentInk
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 2
                        Label {
                            Layout.fillWidth: true
                            text: qsTr("Captured from browser — confirm to save offline")
                            color: AppTheme.ink1
                            font.pixelSize: 12
                            font.weight: Font.DemiBold
                            wrapMode: Text.Wrap
                        }
                        Label {
                            Layout.fillWidth: true
                            text: qsTr("Review the link below and press Enter or click Save offline to download it.")
                            color: AppTheme.ink3
                            font.pixelSize: 11
                            wrapMode: Text.Wrap
                        }
                    }
                }
            }

            Label {
                visible: !sheet.fromBrowser
                Layout.fillWidth: true
                text: qsTr("Save a web article offline as an EPUB, fetch an arXiv paper with metadata, or download an EPUB or PDF.")
                color: AppTheme.ink3
                font.pixelSize: 13
                lineHeight: 1.35
                wrapMode: Text.Wrap
            }

            // Subtle non-hijacking clipboard suggestion pill
            AbstractButton {
                id: clipboardPill
                visible: sheet.clipboardHintUrl !== "" && sheet.trimmedUrl === "" && !sheet.busy && !sheet.succeeded
                Layout.fillWidth: true
                implicitHeight: 34
                hoverEnabled: true
                focusPolicy: Qt.TabFocus
                Accessible.role: Accessible.Button
                Accessible.name: qsTr("Paste link from clipboard: %1").arg(sheet.clipboardHintUrl)
                onClicked: {
                    urlField.text = sheet.clipboardHintUrl
                    sheet.clipboardHintUrl = ""
                    urlField.forceActiveFocus()
                    urlField.cursorPosition = urlField.text.length
                }

                background: Rectangle {
                    radius: Ui.radius(8, AppTheme.radius)
                    color: clipboardPill.pressed ? Ui.tint(AppTheme.accent, 0.18)
                         : clipboardPill.hovered ? Ui.tint(AppTheme.accent, 0.12) : AppTheme.accentSoft
                    border.width: clipboardPill.visualFocus ? 2 : 1
                    border.color: clipboardPill.visualFocus ? AppTheme.accent : Ui.tint(AppTheme.accent, 0.28)
                    Behavior on color { enabled: !AppTheme.reducedMotion; ColorAnimation { duration: 100 } }
                }

                contentItem: RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 12
                    anchors.rightMargin: 12
                    spacing: 8

                    Glyph {
                        Layout.preferredWidth: 14
                        Layout.preferredHeight: 14
                        path: Icons.link
                        color: AppTheme.accentInk
                    }
                    Label {
                        text: qsTr("Paste link from clipboard")
                        color: AppTheme.accentInk
                        font.pixelSize: 12
                        font.weight: Font.DemiBold
                    }
                    Label {
                        Layout.fillWidth: true
                        text: sheet.clipboardHintUrl
                        textFormat: Text.PlainText
                        color: AppTheme.ink3
                        font.pixelSize: 12
                        elide: Text.ElideMiddle
                    }
                }
                HoverHandler { cursorShape: Qt.PointingHandCursor }
            }

            // URL input field
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 8

                TextField {
                    id: urlField
                    Layout.fillWidth: true
                    Layout.preferredHeight: 38
                    enabled: !sheet.busy
                    placeholderText: qsTr("Paste an article, arXiv paper, EPUB, or PDF link…")
                    rightPadding: clearBtn.visible ? 36 : 10
                    Accessible.role: Accessible.EditableText
                    Accessible.name: qsTr("URL to import")
                    onTextChanged: {
                        if (sheet.errorMessage !== "")
                            sheet.errorMessage = ""
                        if (sheet.importedBookId > 0) {
                            sheet.importedBookId = 0
                            sheet.importedTitle = ""
                            sheet.importedKind = ""
                        }
                    }
                    Keys.onReturnPressed: sheet.submit()
                    Keys.onEnterPressed: sheet.submit()
                    Keys.onEscapePressed: sheet.close()

                    IconButton {
                        id: clearBtn
                        visible: urlField.text !== "" && !sheet.busy
                        anchors.right: parent.right
                        anchors.rightMargin: 4
                        anchors.verticalCenter: parent.verticalCenter
                        width: 26
                        height: 26
                        glyph: Icons.close
                        tone: AppTheme.ink3
                        tip: qsTr("Clear")
                        onClicked: {
                            urlField.text = ""
                            sheet.fromBrowser = false
                            sheet.refreshClipboardHint()
                            urlField.forceActiveFocus()
                        }
                    }
                }

                // Live kind detection badge or gentle validation hint
                RowLayout {
                    Layout.fillWidth: true
                    visible: sheet.trimmedUrl !== "" && !sheet.succeeded
                    spacing: 8

                    Rectangle {
                        visible: sheet.detectedKind !== ""
                        implicitHeight: 24
                        implicitWidth: badgeRow.implicitWidth + 18
                        radius: height / 2
                        color: sheet.detectedKind === "arxiv" ? AppTheme.cloudSoft
                             : sheet.detectedKind === "article" ? AppTheme.accentSoft
                             : Ui.tint(AppTheme.ink1, 0.08)
                        border.width: 1
                        border.color: sheet.detectedKind === "arxiv" ? Ui.tint(AppTheme.cloud, 0.30)
                                    : sheet.detectedKind === "article" ? Ui.tint(AppTheme.accent, 0.25)
                                    : AppTheme.hairline

                        Row {
                            id: badgeRow
                            anchors.centerIn: parent
                            spacing: 6
                            Glyph {
                                anchors.verticalCenter: parent.verticalCenter
                                width: 13
                                height: 13
                                path: sheet.detectionBadgeGlyph(sheet.detectedKind)
                                color: sheet.detectedKind === "arxiv" ? AppTheme.cloudInk
                                     : sheet.detectedKind === "article" ? AppTheme.accentInk
                                     : AppTheme.ink2
                            }
                            Label {
                                anchors.verticalCenter: parent.verticalCenter
                                text: sheet.detectionBadgeText(sheet.detectedKind)
                                textFormat: Text.PlainText
                                color: sheet.detectedKind === "arxiv" ? AppTheme.cloudInk
                                     : sheet.detectedKind === "article" ? AppTheme.accentInk
                                     : AppTheme.ink2
                                font.pixelSize: 11
                                font.weight: Font.DemiBold
                            }
                        }
                    }

                    Label {
                        Layout.fillWidth: true
                        visible: sheet.detectedKind === ""
                        text: qsTr("Enter a link starting with http://, https://, or arxiv:")
                        color: AppTheme.ink3
                        font.pixelSize: 12
                        wrapMode: Text.Wrap
                    }

                    Item { Layout.fillWidth: true; visible: sheet.detectedKind !== "" }
                }
            }

            // Optional collection selector
            RowLayout {
                Layout.fillWidth: true
                spacing: 12

                Label {
                    text: qsTr("Add to")
                    color: AppTheme.ink2
                    font.pixelSize: 13
                }

                ComboBox {
                    id: collectionCombo
                    Layout.fillWidth: true
                    enabled: !sheet.busy
                    model: sheet.collectionOptions
                    textRole: "name"
                    valueRole: "id"
                    Accessible.role: Accessible.ComboBox
                    Accessible.name: qsTr("Target collection")
                    onActivated: (index) => {
                        if (index >= 0 && index < sheet.collectionOptions.length)
                            sheet.selectedCollectionId = sheet.collectionOptions[index].id
                    }
                }
            }

            // Collapsible 1-click browser bookmarklet tip
            ColumnLayout {
                visible: !sheet.busy && !sheet.succeeded
                Layout.fillWidth: true
                spacing: 8

                AbstractButton {
                    id: bookmarkletToggle
                    Layout.fillWidth: true
                    implicitHeight: 26
                    hoverEnabled: true
                    focusPolicy: Qt.TabFocus
                    Accessible.role: Accessible.Button
                    Accessible.name: qsTr("Browser bookmarklet tip")
                    HoverHandler { cursorShape: Qt.PointingHandCursor }
                    onClicked: sheet.bookmarkletOpen = !sheet.bookmarkletOpen
                    background: Rectangle {
                        radius: Ui.radius(6, AppTheme.radius)
                        color: bookmarkletToggle.hovered ? Ui.tint(AppTheme.ink1, 0.05) : "transparent"
                        border.width: bookmarkletToggle.visualFocus ? 1.5 : 0
                        border.color: AppTheme.accent
                    }
                    contentItem: RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 4
                        anchors.rightMargin: 4
                        spacing: 6
                        Glyph {
                            Layout.preferredWidth: 11
                            Layout.preferredHeight: 11
                            stroke: 2.2
                            path: sheet.bookmarkletOpen ? Icons.chevronDown : Icons.chevronRight
                            color: AppTheme.ink4
                        }
                        Label {
                            Layout.fillWidth: true
                            text: qsTr("Save from any browser with a 1-click bookmarklet")
                            color: bookmarkletToggle.hovered ? AppTheme.ink2 : AppTheme.ink3
                            font.pixelSize: 12
                            elide: Text.ElideRight
                        }
                    }
                }

                Rectangle {
                    visible: sheet.bookmarkletOpen
                    Layout.fillWidth: true
                    implicitHeight: bmCol.implicitHeight + 20
                    radius: Ui.radius(9, AppTheme.radius)
                    color: Ui.tint(AppTheme.ink1, 0.04)
                    border.width: 1
                    border.color: AppTheme.hairline

                    ColumnLayout {
                        id: bmCol
                        anchors.fill: parent
                        anchors.margins: 10
                        spacing: 8

                        Label {
                            Layout.fillWidth: true
                            text: qsTr("Add a bookmark in your browser with this URL, then click it on any article or arXiv paper to open this confirmation dialog.")
                            color: AppTheme.ink3
                            font.pixelSize: 11
                            wrapMode: Text.Wrap
                            lineHeight: 1.35
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 8
                            Rectangle {
                                Layout.fillWidth: true
                                implicitHeight: 28
                                radius: Ui.radius(6, AppTheme.radius)
                                color: Ui.tint(AppTheme.ink1, 0.05)
                                border.width: 1
                                border.color: AppTheme.hairline
                                Label {
                                    anchors.fill: parent
                                    anchors.leftMargin: 8
                                    anchors.rightMargin: 8
                                    verticalAlignment: Text.AlignVCenter
                                    text: sheet.bookmarkletUrl
                                    textFormat: Text.PlainText
                                    color: AppTheme.ink2
                                    font.family: "monospace"
                                    font.pixelSize: 11
                                    elide: Text.ElideRight
                                }
                            }
                            TextButton {
                                size: "compact"
                                glyph: sheet.bookmarkletCopied ? Icons.check : Icons.copy
                                text: sheet.bookmarkletCopied ? qsTr("Copied") : qsTr("Copy")
                                Accessible.role: Accessible.Button
                                Accessible.name: qsTr("Copy browser bookmarklet")
                                onClicked: {
                                    AppReader.copyText(sheet.bookmarkletUrl)
                                    sheet.bookmarkletCopied = true
                                    copiedResetTimer.restart()
                                    if (sheet.toastHost)
                                        sheet.toastHost.show(qsTr("Copied browser bookmarklet"))
                                }
                            }
                        }
                    }
                }
            }

            // Live progress state while fetching / extracting / packaging
            Rectangle {
                Layout.fillWidth: true
                visible: sheet.busy
                implicitHeight: progressCol.implicitHeight + 20
                radius: Ui.radius(10, AppTheme.radius)
                color: Ui.tint(AppTheme.ink1, 0.04)
                border.width: 1
                border.color: AppTheme.hairline

                ColumnLayout {
                    id: progressCol
                    anchors.fill: parent
                    anchors.margins: 12
                    spacing: 8

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8

                        Label {
                            Layout.fillWidth: true
                            text: sheet.statusText !== "" ? sheet.statusText : qsTr("Working…")
                            textFormat: Text.PlainText
                            color: AppTheme.ink1
                            font.pixelSize: 12
                            font.weight: Font.Medium
                            elide: Text.ElideRight
                        }

                        Label {
                            visible: sheet.importProgress > 0 && sheet.importProgress <= 1
                            text: Math.round(sheet.importProgress * 100) + "%"
                            color: AppTheme.ink3
                            font.pixelSize: 11
                            font.features: ({ "tnum": 1 })
                        }
                    }

                    ProgressBar {
                        Layout.fillWidth: true
                        indeterminate: sheet.importProgress < 0
                        value: Math.max(0, Math.min(1, sheet.importProgress))
                    }
                }
            }

            // Error state
            Rectangle {
                Layout.fillWidth: true
                visible: sheet.errorMessage !== "" && !sheet.busy
                implicitHeight: errorRow.implicitHeight + 20
                radius: Ui.radius(10, AppTheme.radius)
                color: Ui.tint(AppTheme.danger, 0.10)
                border.width: 1
                border.color: Ui.tint(AppTheme.danger, 0.30)

                RowLayout {
                    id: errorRow
                    anchors.fill: parent
                    anchors.margins: 12
                    spacing: 10

                    Glyph {
                        Layout.preferredWidth: 16
                        Layout.preferredHeight: 16
                        Layout.alignment: Qt.AlignTop
                        path: Icons.infoCircle
                        color: AppTheme.danger
                    }
                    Label {
                        Layout.fillWidth: true
                        text: sheet.errorMessage
                        textFormat: Text.PlainText
                        color: AppTheme.danger
                        font.pixelSize: 12
                        wrapMode: Text.Wrap
                    }
                }
            }

            // Success confirmation banner with quick open
            Rectangle {
                Layout.fillWidth: true
                visible: sheet.succeeded
                implicitHeight: successRow.implicitHeight + 22
                radius: Ui.radius(10, AppTheme.radius)
                color: AppTheme.positiveSoft
                border.width: 1
                border.color: Ui.tint(AppTheme.positive, 0.32)

                RowLayout {
                    id: successRow
                    anchors.fill: parent
                    anchors.margins: 12
                    spacing: 10

                    Glyph {
                        Layout.preferredWidth: 18
                        Layout.preferredHeight: 18
                        path: Icons.checkCircle
                        color: AppTheme.positiveInk
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 2

                        Label {
                            Layout.fillWidth: true
                            text: sheet.importedTitle !== ""
                                  ? qsTr("Added “%1”").arg(sheet.importedTitle)
                                  : qsTr("Added to your library")
                            textFormat: Text.PlainText
                            color: AppTheme.ink1
                            font.pixelSize: 13
                            font.weight: Font.DemiBold
                            elide: Text.ElideRight
                        }
                        Label {
                            Layout.fillWidth: true
                            text: sheet.importedKind === "article"
                                  ? qsTr("Saved offline as an EPUB and ready to read.")
                                  : sheet.importedKind === "arxiv"
                                  ? qsTr("Downloaded arXiv PDF with paper metadata.")
                                  : qsTr("Saved offline and ready to read.")
                            color: AppTheme.ink3
                            font.pixelSize: 12
                            wrapMode: Text.Wrap
                        }
                    }
                }
            }

            // Footer actions
            RowLayout {
                Layout.fillWidth: true
                Layout.topMargin: 4
                spacing: 8

                TextButton {
                    visible: sheet.succeeded
                    ghost: true
                    text: qsTr("Add another")
                    onClicked: sheet.resetForAnother()
                }

                Item { Layout.fillWidth: true }

                TextButton {
                    visible: sheet.busy
                    text: qsTr("Cancel")
                    onClicked: AppWebImporter.cancel()
                }

                TextButton {
                    visible: !sheet.busy && !sheet.succeeded
                    ghost: true
                    text: qsTr("Cancel")
                    onClicked: sheet.close()
                }

                TextButton {
                    visible: !sheet.busy && !sheet.succeeded
                    primary: true
                    enabled: sheet.detectedKind !== ""
                    glyph: Icons.download
                    hint: "↵"
                    text: sheet.detectedKind === "article" ? qsTr("Save offline") : qsTr("Add to library")
                    onClicked: sheet.submit()
                }

                TextButton {
                    visible: sheet.succeeded
                    text: qsTr("Done")
                    onClicked: sheet.close()
                }

                TextButton {
                    id: openNowBtn
                    visible: sheet.succeeded
                    primary: true
                    glyph: Icons.book
                    hint: "↵"
                    text: qsTr("Open now")
                    Keys.onReturnPressed: openNowBtn.clicked()
                    Keys.onEnterPressed: openNowBtn.clicked()
                    onClicked: {
                        const bid = sheet.importedBookId
                        sheet.open = false
                        sheet.closed()
                        sheet.openBookRequested(bid)
                    }
                }
            }
        }
    }
}
