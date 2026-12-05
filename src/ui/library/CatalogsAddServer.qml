pragma ComponentBehavior: Bound

import ClothboundCore
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../components"

import "../components/Icons.js" as Icons

// Inline Add OPDS Server form for CatalogsSheet.
Flickable {
    id: form

    property string errorMessage: ""
    property bool showPassword: false

    readonly property string eyeIcon: "M2.5 12 C5 7.5 8.5 5.5 12 5.5 C15.5 5.5 19 7.5 21.5 12 C19 16.5 15.5 18.5 12 18.5 C8.5 18.5 5 16.5 2.5 12 Z M14.8 12 A2.8 2.8 0 1 1 9.2 12 A2.8 2.8 0 1 1 14.8 12 Z"
    readonly property string eyeOffIcon: "M3 3 L21 21 M10.5 5.7 A9.2 9.2 0 0 1 21.5 12 A11.8 11.8 0 0 1 18.2 16.2 M14.2 14.2 A2.8 2.8 0 0 1 9.8 9.8 M6.5 7.8 A11.5 11.5 0 0 0 2.5 12 C5 16.5 8.5 18.5 12 18.5 A9.3 9.3 0 0 0 15 18"

    signal added(string catalogId)
    signal cancelled()

    function reset() {
        form.errorMessage = ""
        form.showPassword = false
        serverNameField.text = ""
        serverUrlField.text = ""
        serverUserField.text = ""
        serverPassField.text = ""
        form.contentY = 0
        serverNameField.forceActiveFocus()
    }

    function submit() {
        const rawUrl = serverUrlField.text.trim()
        const rawName = serverNameField.text.trim()
        if (rawUrl === "") {
            form.errorMessage = qsTr("Enter your OPDS server URL (starting with http:// or https://).")
            serverUrlField.forceActiveFocus()
            return
        }
        if (!/^https?:\/\/.+/i.test(rawUrl)) {
            form.errorMessage = qsTr("Catalog URL must start with http:// or https://.")
            serverUrlField.forceActiveFocus()
            return
        }
        const id = AppOpds.addCatalog(rawName, rawUrl, serverUserField.text.trim(), serverPassField.text)
        if (!id || id === "") {
            form.errorMessage = AppOpds.error || qsTr("Could not add this OPDS server.")
            return
        }
        form.errorMessage = ""
        serverPassField.text = ""
        form.added(id)
    }

    contentWidth: form.width
    contentHeight: addFormCol.implicitHeight + 48
    boundsBehavior: Flickable.StopAtBounds
    clip: true
    ScrollBar.vertical: ScrollBar {}
    SmoothWheel { stepSize: 100 }

    ColumnLayout {
        id: addFormCol
        x: Math.max(28, Math.round((form.width - width) / 2))
        y: 24
        width: Math.min(440, Math.max(280, form.width - 56))
        spacing: 14

        Label {
            Layout.fillWidth: true
            text: qsTr("Connect a self-hosted Calibre-Web, Kavita, Komga, Ubooquity, or Stump server, or any OPDS 1.2 / 2.0 catalog URL.")
            color: AppTheme.ink3
            font.pixelSize: 13
            wrapMode: Text.Wrap
            lineHeight: 1.4
        }

        ColumnLayout {
            Layout.fillWidth: true
            spacing: 5
            Label {
                text: qsTr("Name")
                color: AppTheme.ink2
                font.pixelSize: 12
                font.weight: Font.Medium
            }
            TextField {
                id: serverNameField
                Layout.fillWidth: true
                placeholderText: qsTr("e.g. Home Calibre-Web")
                Accessible.role: Accessible.EditableText
                Accessible.name: qsTr("OPDS server name")
                Keys.onReturnPressed: serverUrlField.forceActiveFocus()
                Keys.onEnterPressed: serverUrlField.forceActiveFocus()
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            spacing: 5
            Label {
                text: qsTr("OPDS URL")
                color: AppTheme.ink2
                font.pixelSize: 12
                font.weight: Font.Medium
            }
            TextField {
                id: serverUrlField
                Layout.fillWidth: true
                placeholderText: qsTr("https://books.example.org/opds")
                Accessible.role: Accessible.EditableText
                Accessible.name: qsTr("OPDS catalog URL")
                onTextChanged: if (form.errorMessage !== "") form.errorMessage = ""
                Keys.onReturnPressed: form.submit()
                Keys.onEnterPressed: form.submit()
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 10

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 5
                Label {
                    text: qsTr("Username (optional)")
                    color: AppTheme.ink2
                    font.pixelSize: 12
                    font.weight: Font.Medium
                }
                TextField {
                    id: serverUserField
                    Layout.fillWidth: true
                    placeholderText: qsTr("Username or email")
                    Accessible.role: Accessible.EditableText
                    Accessible.name: qsTr("OPDS username")
                    Keys.onReturnPressed: serverPassField.forceActiveFocus()
                    Keys.onEnterPressed: serverPassField.forceActiveFocus()
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 5
                Label {
                    text: qsTr("Password (optional)")
                    color: AppTheme.ink2
                    font.pixelSize: 12
                    font.weight: Font.Medium
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 4
                    TextField {
                        id: serverPassField
                        Layout.fillWidth: true
                        placeholderText: qsTr("Password")
                        echoMode: form.showPassword ? TextInput.Normal : TextInput.Password
                        Accessible.role: Accessible.EditableText
                        Accessible.name: qsTr("OPDS password")
                        Keys.onReturnPressed: form.submit()
                        Keys.onEnterPressed: form.submit()
                    }
                    IconButton {
                        Layout.preferredWidth: 30
                        Layout.preferredHeight: 30
                        glyph: form.showPassword ? form.eyeOffIcon : form.eyeIcon
                        tone: AppTheme.ink3
                        tip: form.showPassword ? qsTr("Hide password") : qsTr("Show password")
                        onClicked: form.showPassword = !form.showPassword
                    }
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 7
            Glyph {
                Layout.preferredWidth: 14
                Layout.preferredHeight: 14
                stroke: 1.8
                path: Icons.shieldCheck
                color: AppTheme.positiveInk
            }
            Label {
                Layout.fillWidth: true
                text: qsTr("Password is stored in your desktop keyring")
                color: AppTheme.ink3
                font.pixelSize: 12
                wrapMode: Text.Wrap
            }
        }

        Label {
            visible: form.errorMessage !== ""
            Layout.fillWidth: true
            text: form.errorMessage
            textFormat: Text.PlainText
            color: AppTheme.danger
            font.pixelSize: 12
            wrapMode: Text.Wrap
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: 6
            Item { Layout.fillWidth: true }
            TextButton {
                ghost: true
                text: qsTr("Cancel")
                onClicked: {
                    form.errorMessage = ""
                    form.cancelled()
                }
            }
            TextButton {
                primary: true
                text: qsTr("Add server")
                enabled: serverUrlField.text.trim() !== ""
                onClicked: form.submit()
            }
        }
    }
}
