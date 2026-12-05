pragma ComponentBehavior: Bound

import QtCore
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ClothboundCore
import "../components"

import "../components/Icons.js" as Icons
import "../components/Ui.js" as Ui

// Opt-in experimental Labs features persisted in settings.ini (all default false).
Rectangle {
    id: labsCard

    implicitHeight: labsCol.implicitHeight + 32
    radius: Ui.radius(10, AppTheme.radius)
    color: Ui.tint(AppTheme.ink1, 0.03)
    border.width: 1
    border.color: Ui.tint(AppTheme.ink1, 0.07)
    Accessible.role: Accessible.Grouping
    Accessible.name: qsTr("Labs")

    Settings {
        id: labsSettings
        location: AppRuntime.settingsUrl
        category: "labs"
        property bool pictures: false
        property bool voiceDesign: false
    }

    ColumnLayout {
        id: labsCol
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.margins: 16
        spacing: 12

        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Glyph {
                Layout.preferredWidth: 15
                Layout.preferredHeight: 15
                path: Icons.sparkle
                color: (labsSettings.pictures || labsSettings.voiceDesign) ? AppTheme.accentInk : AppTheme.ink4
            }
            Label {
                Layout.fillWidth: true
                text: qsTr("Labs")
                color: AppTheme.ink1
                font.pixelSize: 13
                font.weight: Font.DemiBold
                elide: Text.ElideRight
            }
            Rectangle {
                implicitHeight: 18
                implicitWidth: expLabel.implicitWidth + 12
                radius: 9
                color: Ui.tint(AppTheme.ink1, 0.07)
                Label {
                    id: expLabel
                    anchors.centerIn: parent
                    text: qsTr("Opt-in")
                    color: AppTheme.ink3
                    font.pixelSize: 10
                    font.weight: Font.DemiBold
                }
            }
        }

        Label {
            Layout.fillWidth: true
            text: qsTr("Experimental reader features, kept off until you choose to try them.")
            color: AppTheme.ink3
            font.pixelSize: 12
            wrapMode: Text.Wrap
            lineHeight: 1.4
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 1
            color: Ui.tint(AppTheme.ink1, 0.06)
        }

        SettingsRow {
            title: qsTr("Book illustrations")
            description: qsTr("Show the Pictures tab in the companion to illustrate scenes while reading.")
            Switch {
                id: picturesSwitch
                Accessible.role: Accessible.CheckBox
                Accessible.name: qsTr("Book illustrations")
                checked: labsSettings.pictures
                onToggled: labsSettings.pictures = picturesSwitch.checked
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 1
            color: Ui.tint(AppTheme.ink1, 0.06)
        }

        SettingsRow {
            title: qsTr("Custom voice designer")
            description: qsTr("Show the Voice Designer in the narrator picker to describe custom voices.")
            Switch {
                id: voiceDesignSwitch
                Accessible.role: Accessible.CheckBox
                Accessible.name: qsTr("Custom voice designer")
                checked: labsSettings.voiceDesign
                onToggled: labsSettings.voiceDesign = voiceDesignSwitch.checked
            }
        }
    }
}
