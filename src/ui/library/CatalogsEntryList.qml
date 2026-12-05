pragma ComponentBehavior: Bound

import ClothboundCore
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../components"

import "../components/Icons.js" as Icons
import "../components/Ui.js" as Ui

// Virtualized OPDS feed entries list backed by a diffed ListModel so "Load more"
// appends new rows in place with zero delegate destruction or scroll jumps.
ListView {
    id: feedList

    property int targetCollectionId: 0
    property string lastNavKey: ""
    readonly property int entryCount: feedModel.count
    readonly property string refreshIcon: "M19 12 A7 7 0 1 1 16.95 7.05 M19 4.5 V8.5 H15"

    signal openBook(int bookId)

    ListModel { id: feedModel }

    function makeRow(e, prevGroup) {
        const gt = String(e.groupTitle || "")
        return {
            groupTitle: gt,
            groupUrl: String(e.groupUrl || ""),
            showGroupHeader: gt !== "" && gt !== prevGroup,
            isNavigation: Boolean(e.isNavigation),
            navigationUrl: String(e.navigationUrl || ""),
            title: String(e.title || ""),
            subtitle: String(e.subtitle || ""),
            author: String(e.author || ""),
            summary: String(e.summary || ""),
            thumbnailUrl: String(e.thumbnailUrl || ""),
            coverUrl: String(e.coverUrl || ""),
            primaryAcquisitionUrl: String(e.primaryAcquisitionUrl || ""),
            primaryFormat: String(e.primaryFormat || ""),
            year: Number(e.year || 0),
            price: String(e.price || ""),
            borrowOnly: Boolean(e.borrowOnly),
            acquisitionsJson: JSON.stringify(e.acquisitions || []),
            categoriesJson: JSON.stringify((e.categories || []).slice(0, 2))
        }
    }

    function parseJsonArray(raw) {
        if (!raw || raw === "" || raw === "[]")
            return []
        try {
            const parsed = JSON.parse(raw)
            return Array.isArray(parsed) ? parsed : []
        } catch (err) {
            return []
        }
    }

    function syncEntries(nextEntries, navKey) {
        const list = nextEntries || []
        const sameView = navKey === feedList.lastNavKey && feedModel.count > 0 && list.length >= feedModel.count
        feedList.lastNavKey = navKey

        if (list.length === 0) {
            if (feedModel.count > 0)
                feedModel.clear()
            return
        }

        if (sameView) {
            let prevGroup = feedModel.count > 0 ? String(feedModel.get(feedModel.count - 1).groupTitle || "") : ""
            for (let i = feedModel.count; i < list.length; ++i) {
                const row = feedList.makeRow(list[i], prevGroup)
                prevGroup = row.groupTitle
                feedModel.append(row)
            }
            return
        }

        let prevGroup = ""
        const common = Math.min(feedModel.count, list.length)
        for (let i = 0; i < common; ++i) {
            const row = feedList.makeRow(list[i], prevGroup)
            prevGroup = row.groupTitle
            feedModel.set(i, row)
        }
        for (let i = common; i < list.length; ++i) {
            const row = feedList.makeRow(list[i], prevGroup)
            prevGroup = row.groupTitle
            feedModel.append(row)
        }
        if (feedModel.count > list.length)
            feedModel.remove(list.length, feedModel.count - list.length)
        if (feedModel.count > 0)
            feedList.positionViewAtBeginning()
    }

    topMargin: 12
    bottomMargin: 20
    spacing: 2
    boundsBehavior: Flickable.StopAtBounds
    maximumFlickVelocity: 4500
    flickDeceleration: 2200
    pixelAligned: true
    clip: true
    model: feedModel
    Accessible.role: Accessible.List
    Accessible.name: qsTr("Catalog entries")
    ScrollBar.vertical: ScrollBar {}
    SmoothWheel { stepSize: 120 }

    delegate: Column {
        id: entryWrap
        required property int index
        required property string groupTitle
        required property string groupUrl
        required property bool showGroupHeader
        required property bool isNavigation
        required property string navigationUrl
        required property string title
        required property string subtitle
        required property string author
        required property string summary
        required property string thumbnailUrl
        required property string coverUrl
        required property string primaryAcquisitionUrl
        required property string primaryFormat
        required property int year
        required property string price
        required property bool borrowOnly
        required property string acquisitionsJson
        required property string categoriesJson

        width: feedList.width

        // Optional OPDS 2.0 group section header.
        Item {
            visible: entryWrap.showGroupHeader
            width: entryWrap.width
            height: visible ? 34 : 0

            RowLayout {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                anchors.leftMargin: 20
                anchors.rightMargin: 20
                anchors.bottomMargin: 6

                Label {
                    Layout.fillWidth: true
                    text: entryWrap.groupTitle
                    textFormat: Text.PlainText
                    color: AppTheme.ink3
                    font.pixelSize: 11
                    font.weight: Font.DemiBold
                    font.letterSpacing: 0.2
                    elide: Text.ElideRight
                }

                AbstractButton {
                    id: seeAllBtn
                    visible: entryWrap.groupUrl !== ""
                    implicitHeight: 20
                    implicitWidth: seeAllLbl.implicitWidth + 4
                    hoverEnabled: true
                    Accessible.role: Accessible.Button
                    Accessible.name: qsTr("See all in %1").arg(entryWrap.groupTitle)
                    HoverHandler { cursorShape: Qt.PointingHandCursor }
                    onClicked: AppOpds.navigate(entryWrap.groupUrl, entryWrap.groupTitle)
                    contentItem: Label {
                        id: seeAllLbl
                        text: qsTr("See all")
                        color: seeAllBtn.hovered ? AppTheme.accent : AppTheme.accentInk
                        font.pixelSize: 12
                        font.weight: Font.Medium
                    }
                }
            }
        }

        // Navigation subsection or book-detail row.
        AbstractButton {
            id: navRow
            readonly property bool isBookNav: entryWrap.thumbnailUrl !== "" || entryWrap.author !== ""
            visible: entryWrap.isNavigation
            x: 12
            width: entryWrap.width - 24
            height: visible ? (navRow.isBookNav ? 64 : (navSub.visible ? 56 : 44)) : 0
            hoverEnabled: true
            focusPolicy: Qt.TabFocus
            Accessible.role: Accessible.ListItem
            Accessible.name: entryWrap.title
            HoverHandler { cursorShape: Qt.PointingHandCursor }
            onClicked: AppOpds.navigate(entryWrap.navigationUrl, entryWrap.title)

            background: Rectangle {
                radius: Ui.radius(8, AppTheme.radius)
                color: navRow.pressed ? AppTheme.fillPressed
                     : navRow.hovered ? AppTheme.fill : "transparent"
                border.width: navRow.visualFocus ? 2 : 0
                border.color: AppTheme.accent
            }

            contentItem: Item {
                Rectangle {
                    id: navIconBox
                    anchors.left: parent.left
                    anchors.leftMargin: 10
                    anchors.verticalCenter: parent.verticalCenter
                    width: navRow.isBookNav ? 34 : 28
                    height: navRow.isBookNav ? 48 : 28
                    radius: Ui.radius(navRow.isBookNav ? 4 : 6, AppTheme.radius)
                    color: Ui.tint(AppTheme.ink1, 0.06)
                    clip: true

                    GeneratedCover {
                        anchors.fill: parent
                        visible: navRow.isBookNav && navCoverImg.status !== Image.Ready
                        title: entryWrap.title
                        author: entryWrap.author
                    }
                    Image {
                        id: navCoverImg
                        anchors.fill: parent
                        visible: navRow.isBookNav
                        source: navRow.isBookNav ? AppOpds.coverImageUrl(entryWrap.thumbnailUrl || entryWrap.coverUrl, AppOpds.activeCatalogId) : ""
                        asynchronous: true
                        cache: true
                        fillMode: Image.PreserveAspectCrop
                        smooth: true
                        mipmap: true
                        sourceSize.width: 96
                        sourceSize.height: 140
                        opacity: navCoverImg.status === Image.Ready ? 1 : 0
                    }
                    Glyph {
                        anchors.centerIn: parent
                        visible: !navRow.isBookNav
                        width: 14
                        height: 14
                        stroke: 1.7
                        path: Icons.books
                        color: AppTheme.ink3
                    }
                }
                Column {
                    anchors.left: navIconBox.right
                    anchors.leftMargin: 12
                    anchors.right: navChevron.left
                    anchors.rightMargin: 10
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 2
                    Label {
                        width: parent.width
                        text: entryWrap.title
                        textFormat: Text.PlainText
                        color: AppTheme.ink1
                        font.family: navRow.isBookNav ? "Literata" : Application.font.family
                        font.pixelSize: 14
                        font.weight: Font.Medium
                        elide: Text.ElideRight
                    }
                    Label {
                        id: navSub
                        visible: text !== ""
                        width: parent.width
                        text: entryWrap.subtitle || entryWrap.author || entryWrap.summary
                        textFormat: Text.PlainText
                        color: AppTheme.ink3
                        font.pixelSize: 12
                        elide: Text.ElideRight
                    }
                }
                Glyph {
                    id: navChevron
                    anchors.right: parent.right
                    anchors.rightMargin: 12
                    anchors.verticalCenter: parent.verticalCenter
                    width: 14
                    height: 14
                    stroke: 2
                    path: Icons.chevronRight
                    color: navRow.hovered ? AppTheme.ink2 : AppTheme.ink4
                }
            }
        }

        // Acquisition publication card.
        Rectangle {
            id: pubCard
            visible: !entryWrap.isNavigation
            x: 12
            width: entryWrap.width - 24
            height: visible ? Math.max(106, pubLayout.implicitHeight + 24) : 0
            radius: Ui.radius(10, AppTheme.radius)
            color: pubHover.hovered ? Ui.tint(AppTheme.ink1, 0.035) : "transparent"
            Behavior on color { enabled: !AppTheme.reducedMotion; ColorAnimation { duration: 100 } }

            readonly property string primaryUrl: entryWrap.primaryAcquisitionUrl
            readonly property string primaryFormat: entryWrap.primaryFormat
            readonly property var dlState: pubCard.primaryUrl !== "" ? (AppOpds.downloadStates[pubCard.primaryUrl] || null) : null
            readonly property string dlStatus: pubCard.dlState ? (pubCard.dlState.status || "") : ""
            readonly property real dlProgress: pubCard.dlState ? (pubCard.dlState.progress || 0) : 0
            readonly property int dlBookId: pubCard.dlState ? (pubCard.dlState.bookId || 0) : 0
            readonly property string dlError: pubCard.dlState ? (pubCard.dlState.error || "") : ""
            readonly property var altAcquisitions: {
                const acqs = feedList.parseJsonArray(entryWrap.acquisitionsJson)
                const seen = {}
                if (pubCard.primaryFormat !== "")
                    seen[pubCard.primaryFormat] = true
                const alt = []
                for (let i = 0; i < acqs.length; ++i) {
                    const f = acqs[i].format || ""
                    if (f !== "" && !seen[f]) {
                        seen[f] = true
                        alt.push(acqs[i])
                    }
                }
                return alt
            }
            readonly property var categoryTags: feedList.parseJsonArray(entryWrap.categoriesJson)

            Accessible.role: Accessible.ListItem
            Accessible.name: entryWrap.title + (entryWrap.author !== "" ? ", " + entryWrap.author : "")

            HoverHandler { id: pubHover }

            RowLayout {
                id: pubLayout
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                anchors.leftMargin: 12
                anchors.rightMargin: 12
                spacing: 14

                Rectangle {
                    Layout.preferredWidth: 54
                    Layout.preferredHeight: 80
                    Layout.alignment: Qt.AlignTop
                    radius: Ui.radius(5, AppTheme.radius)
                    color: AppTheme.fill
                    clip: true

                    GeneratedCover {
                        anchors.fill: parent
                        visible: coverImg.status !== Image.Ready
                        title: entryWrap.title
                        author: entryWrap.author
                    }
                    Image {
                        id: coverImg
                        anchors.fill: parent
                        source: AppOpds.coverImageUrl(entryWrap.thumbnailUrl || entryWrap.coverUrl, AppOpds.activeCatalogId)
                        asynchronous: true
                        cache: true
                        fillMode: Image.PreserveAspectCrop
                        smooth: true
                        mipmap: true
                        sourceSize.width: 140
                        sourceSize.height: 210
                        opacity: coverImg.status === Image.Ready ? 1 : 0
                        Behavior on opacity {
                            enabled: !AppTheme.reducedMotion
                            NumberAnimation { duration: 140; easing.type: Easing.OutCubic }
                        }
                    }
                    Rectangle {
                        anchors.left: parent.left
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                        width: 2
                        color: Qt.rgba(0, 0, 0, 0.22)
                    }
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.alignment: Qt.AlignTop
                    spacing: 4

                    Label {
                        Layout.fillWidth: true
                        text: entryWrap.title || qsTr("Untitled")
                        textFormat: Text.PlainText
                        color: AppTheme.ink1
                        font.family: "Literata"
                        font.pixelSize: 15
                        font.weight: Font.Medium
                        wrapMode: Text.Wrap
                        maximumLineCount: 2
                        elide: Text.ElideRight
                        lineHeight: 1.18
                    }

                    Label {
                        Layout.fillWidth: true
                        visible: text !== ""
                        text: entryWrap.author !== "" && entryWrap.year > 0 ? (entryWrap.author + " · " + entryWrap.year)
                            : entryWrap.author !== "" ? entryWrap.author
                            : entryWrap.year > 0 ? String(entryWrap.year) : ""
                        textFormat: Text.PlainText
                        color: AppTheme.ink2
                        font.pixelSize: 12
                        elide: Text.ElideRight
                    }

                    Flow {
                        Layout.fillWidth: true
                        Layout.topMargin: 2
                        spacing: 5

                        Rectangle {
                            visible: pubCard.primaryFormat !== ""
                            implicitWidth: fmtLbl.implicitWidth + 12
                            implicitHeight: 19
                            radius: Ui.radius(4, AppTheme.radius)
                            color: AppTheme.accentSoft
                            Label {
                                id: fmtLbl
                                anchors.centerIn: parent
                                text: pubCard.primaryFormat.toUpperCase()
                                color: AppTheme.accentInk
                                font.pixelSize: 10
                                font.weight: Font.DemiBold
                                font.letterSpacing: 0.4
                            }
                        }

                        Repeater {
                            model: pubCard.altAcquisitions
                            delegate: AbstractButton {
                                id: altFmtBtn
                                required property var modelData
                                readonly property var altState: AppOpds.downloadStates[altFmtBtn.modelData.href] || null
                                implicitWidth: altFmtLbl.implicitWidth + 12
                                implicitHeight: 19
                                hoverEnabled: true
                                Accessible.role: Accessible.Button
                                Accessible.name: altFmtBtn.altState && altFmtBtn.altState.status === "done"
                                                 ? qsTr("Open %1").arg(altFmtBtn.modelData.format.toUpperCase())
                                                 : qsTr("Download %1").arg(altFmtBtn.modelData.format.toUpperCase())
                                HoverHandler { cursorShape: Qt.PointingHandCursor }
                                ToolTip.visible: altFmtBtn.hovered
                                ToolTip.delay: 400
                                ToolTip.text: altFmtBtn.altState && altFmtBtn.altState.status === "done"
                                              ? qsTr("Open %1").arg(altFmtBtn.modelData.format.toUpperCase())
                                              : qsTr("Download %1 instead").arg(altFmtBtn.modelData.format.toUpperCase())
                                onClicked: {
                                    if (altFmtBtn.altState && altFmtBtn.altState.status === "done" && altFmtBtn.altState.bookId > 0) {
                                        feedList.openBook(altFmtBtn.altState.bookId)
                                    } else {
                                        AppOpds.downloadPublication(
                                            altFmtBtn.modelData.href,
                                            entryWrap.title,
                                            entryWrap.author,
                                            altFmtBtn.modelData.format || "",
                                            feedList.targetCollectionId)
                                    }
                                }
                                background: Rectangle {
                                    radius: Ui.radius(4, AppTheme.radius)
                                    color: altFmtBtn.hovered ? AppTheme.fillHover : Ui.tint(AppTheme.ink1, 0.06)
                                }
                                contentItem: Label {
                                    id: altFmtLbl
                                    anchors.centerIn: parent
                                    text: altFmtBtn.modelData.format.toUpperCase()
                                    color: AppTheme.ink3
                                    font.pixelSize: 10
                                    font.weight: Font.Medium
                                }
                            }
                        }

                        Repeater {
                            model: pubCard.categoryTags
                            delegate: Rectangle {
                                id: tagPill
                                required property string modelData
                                implicitWidth: Math.min(130, catTagLbl.implicitWidth + 12)
                                implicitHeight: 19
                                radius: Ui.radius(4, AppTheme.radius)
                                color: Ui.tint(AppTheme.ink1, 0.05)
                                Label {
                                    id: catTagLbl
                                    anchors.centerIn: parent
                                    width: Math.min(implicitWidth, 118)
                                    text: tagPill.modelData
                                    textFormat: Text.PlainText
                                    color: AppTheme.ink3
                                    font.pixelSize: 10
                                    elide: Text.ElideRight
                                }
                            }
                        }

                        Label {
                            visible: entryWrap.price !== ""
                            height: 19
                            verticalAlignment: Text.AlignVCenter
                            text: entryWrap.price
                            textFormat: Text.PlainText
                            color: AppTheme.ink3
                            font.pixelSize: 11
                        }
                    }

                    Label {
                        Layout.fillWidth: true
                        Layout.topMargin: 2
                        visible: text !== ""
                        text: entryWrap.summary
                        textFormat: Text.PlainText
                        color: AppTheme.ink3
                        font.pixelSize: 12
                        wrapMode: Text.Wrap
                        maximumLineCount: feedModel.count === 1 ? 6 : 2
                        elide: Text.ElideRight
                        lineHeight: 1.38
                    }
                }

                ColumnLayout {
                    Layout.preferredWidth: 104
                    Layout.alignment: Qt.AlignVCenter
                    spacing: 4

                    TextButton {
                        visible: pubCard.dlStatus === "done" && pubCard.dlBookId > 0
                        Layout.alignment: Qt.AlignRight
                        primary: true
                        size: "compact"
                        glyph: Icons.bookOpen
                        text: qsTr("Open")
                        Accessible.role: Accessible.Button
                        Accessible.name: qsTr("Open %1").arg(entryWrap.title)
                        onClicked: feedList.openBook(pubCard.dlBookId)
                    }

                    RowLayout {
                        visible: pubCard.dlStatus === "downloading"
                        Layout.alignment: Qt.AlignRight
                        spacing: 4

                        Rectangle {
                            Layout.preferredWidth: 74
                            Layout.preferredHeight: 28
                            radius: Ui.radius(7, AppTheme.radius)
                            color: AppTheme.accentSoft
                            clip: true
                            Rectangle {
                                anchors.left: parent.left
                                anchors.top: parent.top
                                anchors.bottom: parent.bottom
                                width: Math.max(6, Math.round(parent.width * Math.max(0.08, pubCard.dlProgress)))
                                color: Ui.tint(AppTheme.accent, 0.35)
                                Behavior on width { enabled: !AppTheme.reducedMotion; NumberAnimation { duration: 120 } }
                            }
                            Label {
                                anchors.centerIn: parent
                                text: pubCard.dlProgress > 0.01 ? Math.round(pubCard.dlProgress * 100) + "%" : qsTr("Saving…")
                                color: AppTheme.accentInk
                                font.pixelSize: 11
                                font.weight: Font.DemiBold
                                font.features: ({ "tnum": 1 })
                            }
                        }

                        IconButton {
                            Layout.preferredWidth: 24
                            Layout.preferredHeight: 24
                            glyph: Icons.close
                            tone: AppTheme.ink3
                            tip: qsTr("Cancel download")
                            onClicked: AppOpds.cancelDownload(pubCard.primaryUrl)
                        }
                    }

                    TextButton {
                        id: getBtn
                        visible: pubCard.primaryUrl !== ""
                                 && pubCard.dlStatus !== "downloading"
                                 && !(pubCard.dlStatus === "done" && pubCard.dlBookId > 0)
                        Layout.alignment: Qt.AlignRight
                        size: "compact"
                        glyph: pubCard.dlStatus === "error" ? feedList.refreshIcon : Icons.download
                        text: pubCard.dlStatus === "error" ? qsTr("Retry") : qsTr("Get")
                        Accessible.role: Accessible.Button
                        Accessible.name: pubCard.dlStatus === "error" ? qsTr("Retry downloading %1").arg(entryWrap.title) : qsTr("Download %1").arg(entryWrap.title)
                        ToolTip.visible: getBtn.hovered && pubCard.dlError !== ""
                        ToolTip.delay: 300
                        ToolTip.text: pubCard.dlError
                        onClicked: AppOpds.downloadPublication(
                                       pubCard.primaryUrl,
                                       entryWrap.title,
                                       entryWrap.author,
                                       pubCard.primaryFormat,
                                       feedList.targetCollectionId)
                    }

                    Label {
                        visible: pubCard.dlStatus === "error" && pubCard.dlError !== ""
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignRight
                        text: qsTr("Failed")
                        color: AppTheme.danger
                        font.pixelSize: 11
                    }

                    Label {
                        visible: pubCard.primaryUrl === ""
                        Layout.alignment: Qt.AlignRight
                        text: entryWrap.borrowOnly ? qsTr("Borrow only") : qsTr("No EPUB/PDF")
                        color: AppTheme.ink4
                        font.pixelSize: 11
                    }
                }
            }

            Rectangle {
                anchors.bottom: parent.bottom
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.leftMargin: 12
                anchors.rightMargin: 12
                height: 1
                color: AppTheme.hairline
                opacity: 0.65
            }
        }
    }

    footer: Item {
        width: feedList.width
        height: AppOpds.canLoadMore ? 60 : 8
        TextButton {
            visible: AppOpds.canLoadMore
            anchors.centerIn: parent
            enabled: !AppOpds.loadingMore
            text: AppOpds.loadingMore ? qsTr("Loading…") : qsTr("Load more")
            onClicked: AppOpds.loadMore()
        }
    }
}
