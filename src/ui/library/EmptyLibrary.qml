pragma ComponentBehavior: Bound

import ClothboundCore
import QtQuick
import QtQuick.Controls
import QtQuick.Shapes
import ".."
import "../components"

import "../components/Icons.js" as Icons
import "../components/Ui.js" as Ui

// Journey J1 — An empty library (10_j1_empty_library.html): 72 px wireframe
// ClothboundMark, Literata 28 px "No books yet", auto-detected folder card with
// EPUB/PDF counts and one-click "Add this folder", secondary folder/file
// buttons, and a 520×96 dashed dropzone box.
Column {
    id: empty

    signal addFolders()
    signal addBooks()
    signal browseCatalogs()
    signal addFromUrl()

    readonly property var offer: AppLibraryFinder.found.length > 0 ? AppLibraryFinder.found[0] : null
    readonly property string offerSummary: {
        const _lang = AppTranslator.language
        if (!empty.offer)
            return ""
        const epub = empty.offer.epubCount || 0
        const pdf = empty.offer.pdfCount || 0
        if (epub > 0 && pdf > 0)
            return qsTr("%1 EPUB and %2 PDF files")
                .arg(epub.toLocaleString(Qt.locale(), "f", 0))
                .arg(pdf.toLocaleString(Qt.locale(), "f", 0))
        if (epub > 0)
            return qsTr("%n EPUB files", "", epub)
        if (pdf > 0)
            return qsTr("%n PDF files", "", pdf)
        return qsTr("%n books", "", empty.offer.count || 0)
    }

    spacing: 24
    width: Math.min(520, empty.parent ? empty.parent.width - 48 : 520)

    onVisibleChanged: if (empty.visible) AppLibraryFinder.find(AppLibrary.folders)
    Component.onCompleted: if (empty.visible) AppLibraryFinder.find(AppLibrary.folders)

    // Hero mark, heading & lead.
    Column {
        anchors.horizontalCenter: parent.horizontalCenter
        width: Math.min(440, empty.width)
        spacing: 14

        ClothboundMark {
            anchors.horizontalCenter: parent.horizontalCenter
            wireframe: true
            size: 72
        }

        Label {
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            text: qsTr("No books yet")
            color: AppTheme.ink1
            font.family: "Literata"
            font.pixelSize: 28
            font.weight: Font.Medium
        }

        Label {
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            text: qsTr("Point Clothbound at the folder your books live in. New books there join by themselves, and your files are never changed.")
            color: AppTheme.ink3
            font.pixelSize: 14
            wrapMode: Text.Wrap
            lineHeight: 1.55
        }
    }

    // Auto-detected folder card: one click adds ~/Books.
    AbstractButton {
        id: offerCard
        visible: empty.offer !== null
        width: empty.width
        height: 74
        hoverEnabled: true
        focusPolicy: Qt.StrongFocus
        Accessible.role: Accessible.Button
        Accessible.name: empty.offer ? qsTr("Found books in %1, add this folder").arg(empty.offer.label) : ""
        onClicked: if (empty.offer) AppLibrary.addFolder(empty.offer.path)
        Keys.onReturnPressed: offerCard.clicked()
        Keys.onEnterPressed: offerCard.clicked()

        background: Rectangle {
            radius: Ui.radius(12, AppTheme.radius)
            color: offerCard.pressed ? AppTheme.fillPressed
                 : offerCard.hovered ? AppTheme.fillHover : Ui.tint(AppTheme.ink1, 0.04)
            border.width: offerCard.visualFocus ? 2 : 1
            border.color: offerCard.visualFocus ? AppTheme.accent : Ui.tint(AppTheme.ink1, 0.09)
            Behavior on color { enabled: !AppTheme.reducedMotion; ColorAnimation { duration: 100 } }
        }
        contentItem: Item {
            Rectangle {
                id: folderTile
                anchors.left: parent.left
                anchors.leftMargin: 18
                anchors.verticalCenter: parent.verticalCenter
                width: 40
                height: 40
                radius: Ui.radius(10, AppTheme.radius)
                color: AppTheme.accentSoft
                Glyph {
                    anchors.centerIn: parent
                    width: 20
                    height: 20
                    stroke: 1.7
                    path: Icons.folder
                    color: AppTheme.accentInk
                }
            }
            Column {
                anchors.left: folderTile.right
                anchors.leftMargin: 14
                anchors.right: addPill.left
                anchors.rightMargin: 12
                anchors.verticalCenter: parent.verticalCenter
                spacing: 3
                Label {
                    width: parent.width
                    text: empty.offer ? qsTr("Found books in %1").arg(empty.offer.label) : ""
                    textFormat: Text.PlainText
                    color: AppTheme.ink1
                    font.pixelSize: 13
                    font.weight: Font.DemiBold
                    elide: Text.ElideMiddle
                }
                Label {
                    width: parent.width
                    text: empty.offerSummary
                    color: AppTheme.ink3
                    font.pixelSize: 12
                    font.features: ({ "tnum": 1 })
                    elide: Text.ElideRight
                }
            }
            Rectangle {
                id: addPill
                anchors.right: parent.right
                anchors.rightMargin: 18
                anchors.verticalCenter: parent.verticalCenter
                width: addText.implicitWidth + 28
                height: 32
                radius: Ui.radius(7, AppTheme.radius)
                color: offerCard.pressed ? Qt.darker(AppTheme.accent, 1.12)
                     : offerCard.hovered ? Qt.lighter(AppTheme.accent, 1.05) : AppTheme.accent
                Label {
                    id: addText
                    anchors.centerIn: parent
                    text: qsTr("Add this folder")
                    color: AppTheme.accentOn
                    font.pixelSize: 13
                    font.weight: Font.DemiBold
                }
            }
        }
    }

    // Secondary local & online discovery actions (balanced two-row layout within 520 px).
    Column {
        anchors.horizontalCenter: parent.horizontalCenter
        spacing: 8

        Row {
            anchors.horizontalCenter: parent.horizontalCenter
            spacing: 8
            TextButton {
                primary: empty.offer === null
                text: qsTr("Choose a folder…")
                onClicked: empty.addFolders()
            }
            TextButton {
                text: qsTr("Add single books…")
                onClicked: empty.addBooks()
            }
        }

        Row {
            anchors.horizontalCenter: parent.horizontalCenter
            spacing: 8
            TextButton {
                glyph: Icons.globe
                text: qsTr("Browse free catalogs")
                onClicked: empty.browseCatalogs()
            }
            TextButton {
                glyph: Icons.link
                text: qsTr("Add from URL…")
                onClicked: empty.addFromUrl()
            }
        }
    }

    // 520×96 dashed dropzone box (10_j1_empty_library.html).
    Item {
        id: dropZone
        width: empty.width
        height: 96
        readonly property real r: Ui.radius(12, AppTheme.radius)

        Shape {
            anchors.fill: parent
            preferredRendererType: Shape.CurveRenderer
            ShapePath {
                strokeColor: Ui.tint(AppTheme.ink1, 0.16)
                strokeWidth: 1.5
                strokeStyle: ShapePath.DashLine
                dashPattern: [5, 4]
                fillColor: "transparent"
                capStyle: ShapePath.RoundCap
                PathSvg {
                    path: {
                        const w = dropZone.width - 2
                        const h = dropZone.height - 2
                        const r = dropZone.r
                        if (r <= 0)
                            return "M1 1 H" + (w + 1) + " V" + (h + 1) + " H1 Z"
                        return "M" + (1 + r) + " 1 H" + (w + 1 - r)
                             + " Q" + (w + 1) + " 1 " + (w + 1) + " " + (1 + r)
                             + " V" + (h + 1 - r)
                             + " Q" + (w + 1) + " " + (h + 1) + " " + (w + 1 - r) + " " + (h + 1)
                             + " H" + (1 + r)
                             + " Q1 " + (h + 1) + " 1 " + (h + 1 - r)
                             + " V" + (1 + r)
                             + " Q1 1 " + (1 + r) + " 1 Z"
                    }
                }
            }
        }

        Row {
            anchors.centerIn: parent
            spacing: 10
            Glyph {
                anchors.verticalCenter: parent.verticalCenter
                width: 18
                height: 18
                stroke: 1.8
                path: Icons.download
                color: AppTheme.ink4
            }
            Label {
                anchors.verticalCenter: parent.verticalCenter
                text: AppLibraryFinder.searching
                      ? qsTr("Looking for books…")
                      : qsTr("Or drop books and folders anywhere on the window")
                color: AppTheme.ink4
                font.pixelSize: 13
            }
        }
    }
}
