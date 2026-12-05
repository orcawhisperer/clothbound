pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import ClothboundCore
import "../components"

import "../components/Icons.js" as Icons
import "../components/Ui.js" as Ui

// The book's table of contents beside the page, the current chapter marked.
// Arrows move, ↵ goes, Esc closes.
SidePanel {
    id: panel

    leftEdge: true
    persistKey: "contentsWidth"
    title: qsTr("Contents")
    glyph: Icons.contents

    Accessible.role: Accessible.Pane
    Accessible.name: qsTr("Table of contents")

    signal chosen(int chapter, string fragment)

    function show() {
        panel.open = true
        if (AppReader.contents.length > 0) {
            list.currentIndex = Math.max(0, AppReader.contentsIndex)
            list.positionViewAtIndex(list.currentIndex, ListView.Center)
            list.forceActiveFocus()
        } else {
            panel.forceActiveFocus()
        }
    }

    Label {
        id: bookTitle
        x: 18
        y: 12
        width: parent.width - 36
        text: AppReader.title
        color: panel.look ? panel.look.muted : panel.palette.mid
        font.pixelSize: 12
        elide: Text.ElideRight
    }

    Label {
        anchors.top: bookTitle.bottom
        anchors.topMargin: 24
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.leftMargin: 18
        anchors.rightMargin: 18
        visible: AppReader.contents.length === 0
        text: qsTr("This book has no table of contents.")
        color: panel.look ? panel.look.muted : panel.palette.mid
        font.pixelSize: 13
        wrapMode: Text.Wrap
    }

    ListView {
        id: list
        visible: AppReader.contents.length > 0
        anchors.top: bookTitle.bottom
        anchors.topMargin: 10
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 12
        width: parent.width
        clip: true
        model: AppReader.contents
        boundsBehavior: Flickable.StopAtBounds
        maximumFlickVelocity: 4500
        flickDeceleration: 2200
        pixelAligned: true
        keyNavigationEnabled: true
        highlightMoveDuration: AppTheme.reducedMotion ? 0 : 120
        ScrollBar.vertical: ScrollBar {}
        SmoothWheel { stepSize: 110 }

        Accessible.role: Accessible.List
        Accessible.name: qsTr("Chapters")

        Keys.onReturnPressed: panel.choose(list.currentIndex)
        Keys.onEnterPressed: panel.choose(list.currentIndex)
        Keys.onEscapePressed: panel.close()

        delegate: Item {
            id: row
            required property var modelData
            required property int index
            readonly property bool here: row.index === AppReader.contentsIndex
            width: list.width
            height: Math.max(32, label.implicitHeight + 14)

            Accessible.role: Accessible.ListItem
            Accessible.name: String(row.modelData.title || "")
            Accessible.selected: row.here

            Rectangle {
                anchors.fill: parent
                anchors.leftMargin: 8
                anchors.rightMargin: 8
                radius: Ui.radius(7, AppTheme.radius)
                color: list.currentIndex === row.index && list.activeFocus
                       ? Ui.tint(panel.look ? panel.look.link : panel.palette.link, 0.16)
                       : hover.hovered ? Ui.tint(panel.look ? panel.look.fg : panel.palette.windowText, 0.06)
                       : "transparent"
            }
            Rectangle {
                visible: row.here
                x: 10
                anchors.verticalCenter: parent.verticalCenter
                width: 3
                height: parent.height - 12
                radius: 1.5
                color: panel.look ? (panel.look.accentInk || panel.look.link) : panel.palette.link
            }
            Label {
                id: label
                x: 20 + Math.min(4, Number(row.modelData.depth) || 0) * 14
                width: row.width - x - 18
                anchors.verticalCenter: parent.verticalCenter
                text: String(row.modelData.title || "")
                color: (Number(row.modelData.chapter) < 0)
                       ? (panel.look ? panel.look.muted : panel.palette.mid)
                       : (panel.look ? panel.look.fg : panel.palette.windowText)
                font.pixelSize: (Number(row.modelData.depth) || 0) === 0 ? 13 : 12
                font.weight: row.here ? Font.DemiBold : Font.Normal
                wrapMode: Text.Wrap
                maximumLineCount: 3
                elide: Text.ElideRight
            }
            HoverHandler { id: hover; cursorShape: Qt.PointingHandCursor }
            TapHandler { onTapped: panel.choose(row.index) }
        }
    }

    function choose(index) {
        const entry = AppReader.contents[index]
        if (!entry || entry.chapter < 0)
            return
        panel.close()
        panel.chosen(entry.chapter, String(entry.fragment || ""))
    }
}
