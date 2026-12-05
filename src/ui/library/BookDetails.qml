pragma ComponentBehavior: Bound

import ClothboundCore
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../components"

import "../components/Format.js" as Format
import "../components/Icons.js" as Icons
import "../components/Ui.js" as Ui

// Everything about one book, beside the grid: its cover, non-destructive
// metadata & custom-cover overrides, Offline / M4B status & actions, reading
// facts, collections, and editions to choose between.
FocusScope {
    id: details

    property int bookId: 0
    property string workKey
    property bool open: false
    property var toastHost: null

    readonly property var book: details.bookId > 0 && details.revision >= 0 ? AppLibrary.book(details.bookId) : ({})
    readonly property var editions: details.workKey !== "" && details.revision >= 0 ? AppLibrary.editions(details.workKey) : []
    readonly property var bookStats: details.bookId > 0 && details.revision >= 0 ? AppLibrary.bookReadingStats(details.bookId) : ({})
    readonly property var allCollections: details.revision >= 0 ? AppLibrary.collections : []
    property int revision: 0
    property bool addingShelf: false
    property bool editing: false
    readonly property bool editingMetadata: details.editing

    signal read(int bookId)
    signal listen(int bookId)
    signal offlineExport(int bookId)
    signal closed()

    function showToast(message, actionLabel, callback) {
        if (!details.toastHost)
            return
        if (actionLabel !== undefined && callback !== undefined)
            details.toastHost.show(message, actionLabel, callback)
        else
            details.toastHost.show(message)
    }

    function populateEditorFromBook() {
        const b = details.book || ({})
        editTitleField.text = b.title || ""
        editAuthorField.text = b.author || ""
        editSeriesField.text = b.series || ""
        const idx = Number(b.seriesIndex || 0)
        editSeriesIndexField.text = idx > 0 ? String(Math.floor(idx) === idx ? Math.floor(idx) : idx) : ""
    }

    function beginEdit() {
        if (details.bookId <= 0)
            return
        details.populateEditorFromBook()
        details.editing = true
        editTitleField.forceActiveFocus()
    }

    function cancelEdit() {
        details.editing = false
        details.forceActiveFocus()
    }

    function saveMetadataOverride() {
        if (details.bookId <= 0)
            return
        const rawIdx = editSeriesIndexField.text.trim()
        const fields = {
            title: editTitleField.text.trim(),
            author: editAuthorField.text.trim(),
            series: editSeriesField.text.trim(),
            seriesIndex: rawIdx === "" ? "" : Number(rawIdx)
        }
        if (AppLibrary.setBookMetadataOverride(details.bookId, fields)) {
            details.editing = false
            details.revision++
            details.showToast(qsTr("Metadata saved"))
            details.forceActiveFocus()
        } else {
            details.showToast(qsTr("Could not save metadata"))
        }
    }

    function resetMetadataOverride() {
        if (details.bookId <= 0)
            return
        if (AppLibrary.clearBookMetadataOverride(details.bookId)) {
            details.revision++
            details.populateEditorFromBook()
            details.editing = false
            details.showToast(qsTr("Restored file metadata"))
            details.forceActiveFocus()
        }
    }

    function show(id, key) {
        details.bookId = id
        details.workKey = key
        details.revision++
        details.addingShelf = false
        details.editing = false
        newShelfInput.text = ""
        flick.contentY = 0
        details.open = true
        details.forceActiveFocus()
    }
    function close() {
        if (!details.open)
            return
        details.addingShelf = false
        details.editing = false
        details.open = false
        details.closed()
    }
    function step(delta) {
        if (details.editions.length < 2)
            return
        let at = 0
        for (let i = 0; i < details.editions.length; ++i)
            if (details.editions[i].id === details.bookId)
                at = i
        details.bookId = details.editions[Math.max(0, Math.min(details.editions.length - 1, at + delta))].id
    }
    function formatReadDuration(seconds) {
        const mins = Math.round((seconds || 0) / 60)
        if (seconds <= 0)
            return ""
        if (mins < 1)
            return qsTr("Under 1 min")
        return Format.duration(mins)
    }
    function createAndAssignShelf() {
        const name = newShelfInput.text.trim()
        if (name === "" || details.bookId <= 0)
            return
        const colId = AppLibrary.createCollection(name)
        if (colId > 0)
            AppLibrary.addToCollection(details.bookId, colId)
        newShelfInput.text = ""
        details.addingShelf = false
        details.forceActiveFocus()
    }

    Connections {
        target: AppLibrary
        enabled: details.open
        function onBooksChanged() { details.revision++ }
        function onBookChanged(id) { if (id === details.bookId) details.revision++ }
        function onCollectionsChanged() { details.revision++ }
        function onReadingStatsChanged() { details.revision++ }
    }
    Connections {
        target: AppPicker
        enabled: details.open && details.bookId > 0
        function onCoverImageChosen(url, tag) {
            if (tag !== "book-cover-" + details.bookId)
                return
            if (AppLibrary.setBookCustomCover(details.bookId, url)) {
                details.revision++
                details.showToast(qsTr("Custom cover saved"))
            } else {
                details.showToast(qsTr("Could not set custom cover"))
            }
        }
    }

    Accessible.role: Accessible.Dialog
    Accessible.name: details.book.title ? qsTr("Book details: %1").arg(details.book.title) : qsTr("Book details")

    property real slideProgress: details.open ? 1 : 0
    Behavior on slideProgress {
        enabled: !AppTheme.reducedMotion
        NumberAnimation { duration: 350; easing.type: Easing.OutQuart }
    }
    visible: details.open || details.slideProgress > 0.005
    Keys.onEscapePressed: {
        if (details.addingShelf) {
            details.addingShelf = false
            details.forceActiveFocus()
        } else if (details.editing) {
            details.cancelEdit()
        } else {
            details.close()
        }
    }
    Keys.onReturnPressed: {
        if (!details.addingShelf && !details.editing && (details.book.problem || "") === "")
            details.read(details.bookId)
    }
    Keys.onEnterPressed: {
        if (!details.addingShelf && !details.editing && (details.book.problem || "") === "")
            details.read(details.bookId)
    }
    Keys.onUpPressed: if (!details.addingShelf && !details.editing) details.step(-1)
    Keys.onDownPressed: if (!details.addingShelf && !details.editing) details.step(1)

    // A scrim over the grid; clicking it closes the panel and wheel events stay absorbed.
    Rectangle {
        anchors.fill: parent
        color: AppTheme.scrim
        opacity: details.open ? 1 : 0
        Behavior on opacity {
            enabled: !AppTheme.reducedMotion
            NumberAnimation { duration: 180 }
        }
        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.AllButtons
            onPressed: details.close()
            onWheel: (wheel) => wheel.accepted = true
        }
    }

    Rectangle {
        id: panel
        width: Math.min(480, details.width - 40)
        height: details.height
        x: details.width - panel.width * details.slideProgress
        color: AppTheme.raised
        border.width: 1
        border.color: AppTheme.hairline

        // Clicks and wheel events inside the panel stay inside it.
        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.AllButtons
            onWheel: (wheel) => wheel.accepted = true
        }

        // Pinned top header so the Edit and Close buttons never collide with scrolled text.
        Rectangle {
            id: panelHeader
            anchors.top: parent.top
            anchors.left: parent.left
            anchors.right: parent.right
            height: 52
            z: 3
            color: AppTheme.raised

            Label {
                anchors.left: parent.left
                anchors.leftMargin: 32
                anchors.right: editBtn.visible ? editBtn.left : closeBtn.left
                anchors.rightMargin: 12
                anchors.verticalCenter: parent.verticalCenter
                text: details.book.title || ""
                textFormat: Text.PlainText
                color: AppTheme.ink1
                font.family: "Literata"
                font.pixelSize: 15
                font.weight: Font.Medium
                elide: Text.ElideRight
                opacity: flick.contentY > 280 ? 1 : 0
                Behavior on opacity {
                    enabled: !AppTheme.reducedMotion
                    NumberAnimation { duration: AppTheme.reducedMotion ? 0 : 150 }
                }
            }

            TextButton {
                id: editBtn
                visible: details.bookId > 0
                anchors.right: closeBtn.left
                anchors.rightMargin: 6
                anchors.verticalCenter: parent.verticalCenter
                size: "compact"
                ghost: !details.editing
                glyph: details.editing ? "" : Icons.pen
                text: details.editing ? qsTr("Cancel") : qsTr("Edit")
                Accessible.role: Accessible.Button
                Accessible.name: details.editing ? qsTr("Cancel editing metadata") : qsTr("Edit book metadata")
                onClicked: details.editing ? details.cancelEdit() : details.beginEdit()
            }

            IconButton {
                id: closeBtn
                anchors.right: parent.right
                anchors.rightMargin: 12
                anchors.verticalCenter: parent.verticalCenter
                glyph: Icons.close
                tip: qsTr("Close (Esc)")
                onClicked: details.close()
            }

            Rectangle {
                anchors.bottom: parent.bottom
                anchors.left: parent.left
                anchors.right: parent.right
                height: 1
                color: AppTheme.hairline
                opacity: flick.contentY > 4 ? 1 : 0
                Behavior on opacity {
                    enabled: !AppTheme.reducedMotion
                    NumberAnimation { duration: AppTheme.reducedMotion ? 0 : 140 }
                }
            }
        }

        Flickable {
            id: flick
            anchors.top: panelHeader.bottom
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            contentHeight: content.implicitHeight + 48
            boundsBehavior: Flickable.StopAtBounds
            maximumFlickVelocity: 4500
            flickDeceleration: 2200
            pixelAligned: true
            clip: true
            ScrollBar.vertical: ScrollBar {}
            SmoothWheel { stepSize: 120 }

            ColumnLayout {
                id: content
                x: 32
                y: 12
                width: panel.width - 64
                spacing: 6

                Item {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 300
                    Rectangle {
                        x: cover.x + cover.box.x
                        y: cover.y + cover.box.y + 8
                        width: cover.box.width
                        height: cover.box.height
                        radius: cover.radius
                        color: "black"
                        opacity: AppTheme.light ? 0.16 : 0.42
                    }
                    CoverImage {
                        id: cover
                        anchors.horizontalCenter: parent.horizontalCenter
                        width: 200
                        height: 300
                        source: details.book.cover || ""
                        title: details.book.title || ""
                        author: details.book.author || ""
                        format: details.book.format || ""
                    }
                }

                // Inline non-destructive metadata & custom cover override editor.
                Rectangle {
                    id: editorCard
                    visible: details.editing
                    Layout.fillWidth: true
                    Layout.topMargin: 12
                    implicitHeight: editorCol.implicitHeight + 28
                    radius: Ui.radius(10, AppTheme.radius)
                    color: Ui.tint(AppTheme.ink1, 0.04)
                    border.width: 1
                    border.color: Ui.tint(AppTheme.ink1, 0.10)

                    ColumnLayout {
                        id: editorCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: 14
                        spacing: 10

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 8
                            Label {
                                Layout.fillWidth: true
                                text: qsTr("Edit metadata")
                                color: AppTheme.ink1
                                font.pixelSize: 13
                                font.weight: Font.DemiBold
                            }
                            TextButton {
                                size: "compact"
                                glyph: Icons.picture
                                text: qsTr("Change cover…")
                                Accessible.role: Accessible.Button
                                Accessible.name: qsTr("Change book cover image")
                                onClicked: AppPicker.chooseCoverImage("book-cover-" + details.bookId)
                            }
                        }

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 4
                            Label {
                                text: qsTr("Title")
                                color: AppTheme.ink3
                                font.pixelSize: 11
                                font.weight: Font.Medium
                            }
                            TextField {
                                id: editTitleField
                                Layout.fillWidth: true
                                placeholderText: qsTr("Book title")
                                Accessible.role: Accessible.EditableText
                                Accessible.name: qsTr("Book title")
                                Keys.onReturnPressed: details.saveMetadataOverride()
                                Keys.onEnterPressed: details.saveMetadataOverride()
                                Keys.onEscapePressed: details.cancelEdit()
                            }
                        }

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 4
                            Label {
                                text: qsTr("Author")
                                color: AppTheme.ink3
                                font.pixelSize: 11
                                font.weight: Font.Medium
                            }
                            TextField {
                                id: editAuthorField
                                Layout.fillWidth: true
                                placeholderText: qsTr("Author")
                                Accessible.role: Accessible.EditableText
                                Accessible.name: qsTr("Book author")
                                Keys.onReturnPressed: details.saveMetadataOverride()
                                Keys.onEnterPressed: details.saveMetadataOverride()
                                Keys.onEscapePressed: details.cancelEdit()
                            }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 8
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 4
                                Label {
                                    text: qsTr("Series")
                                    color: AppTheme.ink3
                                    font.pixelSize: 11
                                    font.weight: Font.Medium
                                }
                                TextField {
                                    id: editSeriesField
                                    Layout.fillWidth: true
                                    placeholderText: qsTr("Series name")
                                    Accessible.role: Accessible.EditableText
                                    Accessible.name: qsTr("Series name")
                                    Keys.onReturnPressed: details.saveMetadataOverride()
                                    Keys.onEnterPressed: details.saveMetadataOverride()
                                    Keys.onEscapePressed: details.cancelEdit()
                                }
                            }
                            ColumnLayout {
                                Layout.preferredWidth: 88
                                spacing: 4
                                Label {
                                    text: qsTr("Series #")
                                    color: AppTheme.ink3
                                    font.pixelSize: 11
                                    font.weight: Font.Medium
                                }
                                TextField {
                                    id: editSeriesIndexField
                                    Layout.fillWidth: true
                                    placeholderText: "1"
                                    Accessible.role: Accessible.EditableText
                                    Accessible.name: qsTr("Series number")
                                    Keys.onReturnPressed: details.saveMetadataOverride()
                                    Keys.onEnterPressed: details.saveMetadataOverride()
                                    Keys.onEscapePressed: details.cancelEdit()
                                }
                            }
                        }

                        Label {
                            Layout.fillWidth: true
                            text: qsTr("Saved in Clothbound's library only — your book file is never modified.")
                            color: AppTheme.ink4
                            font.pixelSize: 11
                            wrapMode: Text.Wrap
                        }

                        Flow {
                            Layout.fillWidth: true
                            spacing: 8
                            TextButton {
                                primary: true
                                size: "compact"
                                text: qsTr("Save")
                                Accessible.role: Accessible.Button
                                Accessible.name: qsTr("Save metadata changes")
                                onClicked: details.saveMetadataOverride()
                            }
                            TextButton {
                                ghost: true
                                size: "compact"
                                text: qsTr("Cancel")
                                onClicked: details.cancelEdit()
                            }
                            TextButton {
                                visible: Boolean(details.book.hasMetadataOverride)
                                ghost: true
                                size: "compact"
                                text: qsTr("Reset to file metadata")
                                Accessible.role: Accessible.Button
                                Accessible.name: qsTr("Reset to file metadata")
                                onClicked: details.resetMetadataOverride()
                            }
                        }
                    }
                }

                Item { Layout.preferredHeight: details.editing ? 6 : 18 }

                Label {
                    visible: !details.editing
                    Layout.fillWidth: true
                    text: details.book.title || ""
                    textFormat: Text.PlainText
                    color: AppTheme.ink1
                    font.family: "Literata"
                    font.pixelSize: 24
                    font.weight: Font.Medium
                    wrapMode: Text.Wrap
                    lineHeight: 1.12
                }
                Label {
                    visible: !details.editing && text !== ""
                    Layout.fillWidth: true
                    text: details.book.author || ""
                    textFormat: Text.PlainText
                    color: AppTheme.ink2
                    font.pixelSize: 15
                    wrapMode: Text.Wrap
                }
                Label {
                    visible: !details.editing && text !== ""
                    Layout.fillWidth: true
                    text: details.book.editionLine || ""
                    textFormat: Text.PlainText
                    color: AppTheme.ink3
                    font.pixelSize: 13
                    wrapMode: Text.Wrap
                }

                // Offline audio & M4B status pills.
                Flow {
                    visible: Boolean(details.book.downloaded) || Boolean(details.book.hasAudiobook)
                    Layout.fillWidth: true
                    Layout.topMargin: 6
                    spacing: 6

                    Rectangle {
                        visible: Boolean(details.book.downloaded)
                        implicitHeight: 24
                        implicitWidth: dlPillRow.implicitWidth + 16
                        radius: 12
                        color: AppTheme.positiveSoft
                        border.width: 1
                        border.color: Ui.tint(AppTheme.positive, 0.28)
                        Accessible.role: Accessible.StaticText
                        Accessible.name: qsTr("Downloaded for offline listening")
                        Row {
                            id: dlPillRow
                            anchors.centerIn: parent
                            spacing: 5
                            Glyph {
                                anchors.verticalCenter: parent.verticalCenter
                                width: 12
                                height: 12
                                stroke: 2
                                path: Icons.download
                                color: AppTheme.positiveInk
                            }
                            Label {
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("Downloaded")
                                color: AppTheme.positiveInk
                                font.pixelSize: 11
                                font.weight: Font.DemiBold
                            }
                        }
                    }

                    Rectangle {
                        visible: Boolean(details.book.hasAudiobook)
                        implicitHeight: 24
                        implicitWidth: m4bPillRow.implicitWidth + 16
                        radius: 12
                        color: AppTheme.accentSoft
                        border.width: 1
                        border.color: Ui.tint(AppTheme.accent, 0.28)
                        Accessible.role: Accessible.StaticText
                        Accessible.name: qsTr("M4B audiobook saved")
                        Row {
                            id: m4bPillRow
                            anchors.centerIn: parent
                            spacing: 5
                            Glyph {
                                anchors.verticalCenter: parent.verticalCenter
                                width: 12
                                height: 12
                                stroke: 2
                                path: Icons.disc
                                color: AppTheme.accentInk
                            }
                            Label {
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("M4B saved")
                                color: AppTheme.accentInk
                                font.pixelSize: 11
                                font.weight: Font.DemiBold
                            }
                        }
                    }
                }

                Label {
                    Layout.fillWidth: true
                    Layout.topMargin: 8
                    visible: (details.book.problem || "") !== ""
                    text: details.book.problem || ""
                    textFormat: Text.PlainText
                    color: AppTheme.danger
                    font.pixelSize: 13
                    wrapMode: Text.Wrap
                }

                RowLayout {
                    Layout.topMargin: 16
                    Layout.fillWidth: true
                    spacing: 8

                    TextButton {
                        Layout.fillWidth: true
                        primary: true
                        size: "large"
                        enabled: (details.book.problem || "") === ""
                        glyph: Icons.book
                        hint: "↵"
                        text: {
                            const _lang = AppTranslator.language
                            return details.book.finished ? qsTr("Read again")
                                : (details.book.progress || 0) > 0.005
                                  ? qsTr("Continue · %1%").arg(Math.round(details.book.progress * 100).toLocaleString(Qt.locale(), "f", 0))
                                  : qsTr("Read")
                        }
                        onClicked: details.read(details.bookId)
                    }

                    TextButton {
                        size: "large"
                        enabled: (details.book.problem || "") === ""
                        glyph: Icons.headphones
                        text: qsTr("Listen")
                        onClicked: details.listen(details.bookId)
                    }
                }

                TextButton {
                    Layout.fillWidth: true
                    Layout.topMargin: 2
                    size: "normal"
                    enabled: (details.book.problem || "") === ""
                    glyph: Icons.download
                    text: qsTr("Download / Export M4B")
                    Accessible.role: Accessible.Button
                    Accessible.name: qsTr("Download narration for offline or export M4B audiobook")
                    onClicked: details.offlineExport(details.bookId)
                }

                // Facts, in a quiet two-column table.
                GridLayout {
                    Layout.topMargin: 18
                    Layout.fillWidth: true
                    columns: 2
                    columnSpacing: 16
                    rowSpacing: 6

                    component Fact: Label {
                        color: AppTheme.ink3
                        font.pixelSize: 13
                    }
                    component Value: Label {
                        Layout.fillWidth: true
                        textFormat: Text.PlainText
                        color: AppTheme.ink1
                        font.pixelSize: 13
                        font.features: ({ "tnum": 1 })
                        wrapMode: Text.Wrap
                    }

                    Fact { text: qsTr("Format") }
                    Value {
                        text: {
                            const _lang = AppTranslator.language
                            const label = details.book.isArticle ? qsTr("Web article") : (details.book.format || "").toUpperCase()
                            return label + " · " + Format.size(details.book.size || 0, Qt.locale())
                        }
                    }

                    Fact { text: qsTr("Length"); visible: lengthValue.text !== "" }
                    Value {
                        id: lengthValue
                        visible: text !== ""
                        text: {
                            const parts = []
                            if ((details.book.pages || 0) > 0)
                                parts.push(qsTr("%n pages", "", details.book.pages))
                            if (details.book.format === "epub" && (details.book.chapters || 0) > 0)
                                parts.push(qsTr("%n chapters", "", details.book.chapters))
                            return parts.join(" · ")
                        }
                    }

                    Fact { text: details.book.progress > 0.005 && !details.book.finished ? qsTr("Time left") : qsTr("Reading time"); visible: timeValue.text !== "" }
                    Value {
                        id: timeValue
                        visible: text !== ""
                        text: (details.book.minutesLeft || 0) > 0 && AppTranslator.language !== "" ? qsTr("About %1").arg(Format.duration(details.book.minutesLeft)) : ""
                    }

                    Fact { text: qsTr("Time read"); visible: readTimeValue.text !== "" }
                    Value {
                        id: readTimeValue
                        visible: text !== ""
                        text: {
                            const sec = details.book.secondsRead || 0
                            if (sec <= 0)
                                return ""
                            const base = details.formatReadDuration(sec)
                            const days = details.bookStats.daysRead || 0
                            if (days > 0)
                                return base + " · " + qsTr("%n days", "", days)
                            return base
                        }
                    }

                    Fact { text: qsTr("Last read"); visible: lastReadValue.text !== "" }
                    Value {
                        id: lastReadValue
                        visible: text !== ""
                        text: {
                            const _lang = AppTranslator.language
                            const day = details.bookStats.lastDay || ""
                            if (day === "")
                                return ""
                            const d = Date.fromLocaleString(Qt.locale("C"), day, "yyyy-MM-dd")
                            return isNaN(d.getTime()) ? day : d.toLocaleDateString(Qt.locale(), Locale.ShortFormat)
                        }
                    }

                    Fact { text: qsTr("Language"); visible: languageValue.text !== "" }
                    Value {
                        id: languageValue
                        visible: text !== ""
                        text: details.book.language ? Qt.locale(details.book.language).nativeLanguageName || details.book.language : ""
                    }

                    Fact { text: qsTr("ISBN"); visible: (details.book.isbn || "") !== "" }
                    Value { visible: text !== ""; text: details.book.isbn || "" }

                    Fact { text: qsTr("Series"); visible: (details.book.series || "") !== "" }
                    Value {
                        visible: text !== ""
                        text: {
                            const s = details.book.series || ""
                            const idx = details.book.seriesIndex || 0
                            if (s === "")
                                return ""
                            return idx > 0 ? (s + " · #" + (Math.floor(idx) === idx ? Math.floor(idx) : idx)) : s
                        }
                    }

                    Fact {
                        text: qsTr("Source")
                        visible: (details.book.sourceUrl || "") !== ""
                        Layout.alignment: Qt.AlignVCenter
                    }
                    RowLayout {
                        visible: (details.book.sourceUrl || "") !== ""
                        Layout.fillWidth: true
                        spacing: 6
                        Label {
                            Layout.fillWidth: true
                            text: {
                                const raw = details.book.sourceUrl || ""
                                if (raw === "")
                                    return ""
                                const clean = raw.replace(/^https?:\/\/(?:www\.)?/i, "")
                                return clean.length > 48 ? clean.slice(0, 48) + "…" : clean
                            }
                            textFormat: Text.PlainText
                            color: AppTheme.ink1
                            font.pixelSize: 13
                            elide: Text.ElideRight
                            HoverHandler { id: sourceHover }
                            ToolTip.visible: sourceHover.hovered && (details.book.sourceUrl || "") !== ""
                            ToolTip.text: details.book.sourceUrl || ""
                            ToolTip.delay: 350
                        }
                        IconButton {
                            Layout.preferredWidth: 26
                            Layout.preferredHeight: 26
                            glyph: Icons.copy
                            tone: AppTheme.ink3
                            tip: qsTr("Copy source link")
                            onClicked: {
                                const url = details.book.sourceUrl || ""
                                if (url !== "") {
                                    AppReader.copyText(url)
                                    details.showToast(qsTr("Copied source link"))
                                }
                            }
                        }
                    }

                    Fact {
                        text: qsTr("Citation")
                        visible: details.bookId > 0 && (details.book.title || "") !== ""
                        Layout.alignment: Qt.AlignVCenter
                    }
                    Row {
                        visible: details.bookId > 0 && (details.book.title || "") !== ""
                        Layout.fillWidth: true
                        spacing: 6

                        component CitePill: AbstractButton {
                            id: citePill
                            property string styleName
                            property string copiedMessage
                            implicitHeight: 26
                            implicitWidth: citePillRow.implicitWidth + 16
                            hoverEnabled: true
                            focusPolicy: Qt.TabFocus
                            Accessible.role: Accessible.Button
                            Accessible.name: qsTr("Copy %1 citation").arg(citePill.text)
                            onClicked: {
                                const cited = AppReader.formatBookCitation(details.book, citePill.styleName)
                                if (cited !== "") {
                                    AppReader.copyText(cited)
                                    details.showToast(citePill.copiedMessage)
                                }
                            }
                            background: Rectangle {
                                radius: Ui.radius(13, AppTheme.radius)
                                color: citePill.pressed ? Ui.tint(AppTheme.ink1, 0.12)
                                     : citePill.hovered ? Ui.tint(AppTheme.ink1, 0.08) : Ui.tint(AppTheme.ink1, 0.04)
                                border.width: citePill.visualFocus ? 2 : 1
                                border.color: citePill.visualFocus ? AppTheme.accent : Ui.tint(AppTheme.ink1, 0.12)
                                Behavior on color { enabled: !AppTheme.reducedMotion; ColorAnimation { duration: 90 } }
                            }
                            contentItem: Item {
                                Row {
                                    id: citePillRow
                                    anchors.centerIn: parent
                                    spacing: 5
                                    Glyph {
                                        anchors.verticalCenter: parent.verticalCenter
                                        width: 11.5
                                        height: 11.5
                                        stroke: 2
                                        path: Icons.copy
                                        color: AppTheme.ink3
                                    }
                                    Label {
                                        anchors.verticalCenter: parent.verticalCenter
                                        text: citePill.text
                                        color: AppTheme.ink1
                                        font.pixelSize: 12
                                        font.weight: Font.Medium
                                    }
                                }
                            }
                            HoverHandler { cursorShape: Qt.PointingHandCursor }
                        }

                        CitePill {
                            text: "BibTeX"
                            styleName: "bibtex"
                            copiedMessage: qsTr("Copied BibTeX")
                        }
                        CitePill {
                            text: "APA"
                            styleName: "apa"
                            copiedMessage: qsTr("Copied APA")
                        }
                    }
                }

                // Collections membership with color swatches.
                Label {
                    Layout.topMargin: 18
                    text: qsTr("Collections")
                    color: AppTheme.ink4
                    font.pixelSize: 11
                    font.weight: Font.DemiBold
                    font.letterSpacing: 0.22
                }
                Flow {
                    Layout.fillWidth: true
                    spacing: 6

                    Repeater {
                        model: details.allCollections
                        delegate: AbstractButton {
                            id: shelfPill
                            required property var modelData
                            readonly property bool member: details.revision >= 0 && AppLibrary.isInCollection(details.bookId, shelfPill.modelData.id)
                            implicitHeight: 30
                            implicitWidth: shelfPillRow.implicitWidth + 20
                            hoverEnabled: true
                            focusPolicy: Qt.TabFocus
                            Accessible.role: Accessible.CheckBox
                            Accessible.checkable: true
                            Accessible.checked: shelfPill.member
                            Accessible.name: shelfPill.member ? qsTr("Remove from %1").arg(shelfPill.modelData.name)
                                                              : qsTr("Add to %1").arg(shelfPill.modelData.name)
                            ToolTip.visible: shelfPill.hovered
                            ToolTip.delay: 400
                            ToolTip.text: shelfPill.member ? qsTr("Remove from %1").arg(shelfPill.modelData.name)
                                                           : qsTr("Add to %1").arg(shelfPill.modelData.name)
                            onClicked: {
                                if (shelfPill.member)
                                    AppLibrary.removeFromCollection(details.bookId, shelfPill.modelData.id)
                                else
                                    AppLibrary.addToCollection(details.bookId, shelfPill.modelData.id)
                            }
                            background: Rectangle {
                                radius: Ui.radius(15, AppTheme.radius)
                                color: shelfPill.member ? AppTheme.accentSoft
                                     : shelfPill.hovered ? Ui.tint(AppTheme.ink1, 0.07) : "transparent"
                                border.width: shelfPill.visualFocus ? 2 : 1
                                border.color: shelfPill.visualFocus || shelfPill.member ? AppTheme.accent : Ui.tint(AppTheme.ink1, 0.14)
                            }
                            contentItem: Item {
                                Row {
                                    id: shelfPillRow
                                    anchors.centerIn: parent
                                    spacing: 6
                                    Rectangle {
                                        anchors.verticalCenter: parent.verticalCenter
                                        width: 8
                                        height: 8
                                        radius: Ui.radius(2, AppTheme.radius)
                                        color: Ui.collectionColor(shelfPill.modelData.name)
                                        opacity: shelfPill.member ? 1.0 : (shelfPill.hovered ? 0.85 : 0.42)
                                    }
                                    Label {
                                        anchors.verticalCenter: parent.verticalCenter
                                        text: shelfPill.modelData.name
                                        textFormat: Text.PlainText
                                        color: shelfPill.member ? AppTheme.ink1 : (shelfPill.hovered ? AppTheme.ink1 : AppTheme.ink3)
                                        font.pixelSize: 12
                                        font.weight: shelfPill.member ? Font.Medium : Font.Normal
                                    }
                                    Glyph {
                                        anchors.verticalCenter: parent.verticalCenter
                                        width: shelfPill.member ? 12 : 10
                                        height: shelfPill.member ? 12 : 10
                                        stroke: shelfPill.member ? 2.3 : 2.0
                                        path: shelfPill.member ? Icons.check : Icons.plus
                                        color: shelfPill.member ? AppTheme.accentInk : AppTheme.ink4
                                    }
                                }
                            }
                        }
                    }

                    AbstractButton {
                        id: addShelfBtn
                        visible: !details.addingShelf
                        implicitHeight: 30
                        implicitWidth: addShelfLabel.implicitWidth + 20
                        hoverEnabled: true
                        focusPolicy: Qt.TabFocus
                        Accessible.role: Accessible.Button
                        Accessible.name: qsTr("New collection")
                        onClicked: {
                            details.addingShelf = true
                            newShelfInput.forceActiveFocus()
                        }
                        background: Rectangle {
                            radius: Ui.radius(15, AppTheme.radius)
                            color: addShelfBtn.hovered ? Ui.tint(AppTheme.ink1, 0.08) : "transparent"
                            border.width: addShelfBtn.visualFocus ? 2 : 1
                            border.color: addShelfBtn.visualFocus ? AppTheme.accent : Ui.tint(AppTheme.ink1, 0.14)
                        }
                        contentItem: Label {
                            id: addShelfLabel
                            text: qsTr("+ New collection")
                            color: AppTheme.ink3
                            font.pixelSize: 12
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    visible: details.addingShelf
                    spacing: 6
                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 32
                        radius: Ui.radius(7, AppTheme.radius)
                        color: Ui.tint(AppTheme.ink1, 0.06)
                        border.width: 1.5
                        border.color: AppTheme.accent
                        TextInput {
                            id: newShelfInput
                            anchors.fill: parent
                            anchors.leftMargin: 10
                            anchors.rightMargin: 10
                            verticalAlignment: TextInput.AlignVCenter
                            color: AppTheme.ink1
                            font.pixelSize: 13
                            selectByMouse: true
                            Accessible.role: Accessible.EditableText
                            Accessible.name: qsTr("New collection name")
                            Keys.onReturnPressed: details.createAndAssignShelf()
                            Keys.onEnterPressed: details.createAndAssignShelf()
                            Keys.onEscapePressed: {
                                details.addingShelf = false
                                details.forceActiveFocus()
                            }
                            Text {
                                anchors.fill: parent
                                verticalAlignment: Text.AlignVCenter
                                visible: newShelfInput.text === ""
                                text: qsTr("Collection name…")
                                color: AppTheme.ink4
                                font: newShelfInput.font
                            }
                        }
                    }
                    TextButton {
                        primary: true
                        text: qsTr("Add")
                        enabled: newShelfInput.text.trim() !== ""
                        onClicked: details.createAndAssignShelf()
                    }
                }

                // Editions of the same work, to choose between.
                Label {
                    Layout.topMargin: 22
                    visible: details.editions.length > 1
                    text: qsTr("%n editions", "", details.editions.length)
                    color: AppTheme.ink1
                    font.pixelSize: 15
                    font.weight: Font.DemiBold
                }
                Label {
                    Layout.fillWidth: true
                    visible: details.editions.length > 1
                    text: qsTr("↑ ↓ to choose, ↵ to read")
                    color: AppTheme.ink3
                    font.pixelSize: 12
                }
                Repeater {
                    model: details.editions.length > 1 ? details.editions : []
                    delegate: Rectangle {
                        id: edition
                        required property var modelData
                        readonly property bool chosen: edition.modelData.id === details.bookId
                        Layout.fillWidth: true
                        Layout.preferredHeight: 76
                        radius: Ui.radius(8, AppTheme.radius)
                        color: edition.chosen ? AppTheme.accentSoft : editionHover.hovered ? Ui.tint(AppTheme.ink1, 0.06) : "transparent"
                        border.width: edition.chosen ? 1.5 : 0
                        border.color: AppTheme.accent
                        Accessible.role: Accessible.ListItem
                        Accessible.selected: edition.chosen
                        Accessible.name: edition.modelData.editionLine || edition.modelData.title || ""

                        CoverImage {
                            id: editionCover
                            x: 10
                            y: 8
                            width: 40
                            height: 60
                            source: edition.modelData.cover
                            title: edition.modelData.title
                            author: edition.modelData.author
                            format: edition.modelData.format || ""
                        }
                        Column {
                            anchors.left: editionCover.right
                            anchors.leftMargin: 14
                            anchors.right: parent.right
                            anchors.rightMargin: 12
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: 3
                            Label {
                                width: parent.width
                                text: edition.modelData.editionLine || edition.modelData.title
                                textFormat: Text.PlainText
                                color: AppTheme.ink1
                                font.pixelSize: 13
                                font.weight: Font.Medium
                                elide: Text.ElideRight
                            }
                            Label {
                                width: parent.width
                                text: {
                                    const parts = [edition.modelData.format.toUpperCase()]
                                    if (edition.modelData.finished)
                                        parts.push(qsTr("Finished"))
                                    else if (edition.modelData.progress > 0.005)
                                        parts.push(qsTr("%1% read").arg(Math.round(edition.modelData.progress * 100)))
                                    if (edition.modelData.title !== details.book.title)
                                        parts.push(edition.modelData.title)
                                    return parts.join(" · ")
                                }
                                textFormat: Text.PlainText
                                color: AppTheme.ink3
                                font.pixelSize: 12
                                font.features: ({ "tnum": 1 })
                                elide: Text.ElideRight
                            }
                        }
                        HoverHandler { id: editionHover; cursorShape: Qt.PointingHandCursor }
                        TapHandler {
                            onTapped: details.bookId = edition.modelData.id
                            onDoubleTapped: {
                                if ((edition.modelData.problem || "") === "")
                                    details.read(edition.modelData.id)
                            }
                        }
                    }
                }

                Label {
                    Layout.topMargin: 22
                    visible: (details.book.description || "") !== ""
                    text: qsTr("About this book")
                    color: AppTheme.ink1
                    font.pixelSize: 15
                    font.weight: Font.DemiBold
                }
                Label {
                    Layout.fillWidth: true
                    visible: text !== ""
                    text: details.book.description || ""
                    color: AppTheme.ink2
                    font.pixelSize: 13
                    wrapMode: Text.Wrap
                    lineHeight: 1.45
                    textFormat: Text.PlainText
                }

                // Actions wrap onto a second line in a narrow panel.
                Flow {
                    Layout.topMargin: 24
                    Layout.fillWidth: true
                    spacing: 8
                    TextButton {
                        visible: !details.book.finished
                        text: details.book.wantToRead ? qsTr("On Want to read") : qsTr("Want to read")
                        glyph: Icons.bookmark
                        onClicked: AppLibrary.setWantToRead(details.bookId, !details.book.wantToRead)
                    }
                    TextButton {
                        text: details.book.finished ? qsTr("Mark unread") : qsTr("Mark finished")
                        glyph: Icons.check
                        onClicked: AppLibrary.setFinished(details.bookId, !details.book.finished)
                    }
                    TextButton {
                        text: qsTr("Show file")
                        glyph: Icons.folder
                        onClicked: AppLibrary.showInFolder(details.bookId)
                    }
                    IconButton {
                        glyph: Icons.trash
                        tip: qsTr("Remove from the library (the file stays)")
                        tone: AppTheme.ink3
                        onClicked: {
                            const id = details.bookId
                            const titleText = details.book.title || ""
                            AppLibrary.setHidden(id, true)
                            details.close()
                            details.showToast(qsTr("Removed “%1” from the library").arg(titleText), qsTr("Undo"),
                                              function() { AppLibrary.setHidden(id, false) })
                        }
                    }
                }
                Label {
                    Layout.fillWidth: true
                    Layout.topMargin: 10
                    text: details.book.path || ""
                    textFormat: Text.PlainText
                    color: AppTheme.ink4
                    font.pixelSize: 11
                    wrapMode: Text.WrapAnywhere
                }
            }
        }
    }
}
