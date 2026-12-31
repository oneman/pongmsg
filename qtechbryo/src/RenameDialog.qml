import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material

Dialog {
    id: dialog
    objectName: "renameDialog"

    property var chat: null

    function ask(chat) {
        dialog.chat = chat
        dialog.open()
    }

    anchors.centerIn: Overlay.overlay
    modal: true
    title: qsTr("Rename")
    Material.roundedScale: theme.radius
    background: Rectangle {
        color: theme.background
        border.color: theme.colors.selection
        radius: theme.radius
    }
    footer: DialogButtons {}
    onOpened: {
        field.text = chat.name
        field.selectAll()
        field.forceActiveFocus()
    }
    onAccepted: backend.rename(chat, field.text)

    TextField {
        id: field
        objectName: "nameField"
        implicitWidth: 380
        placeholderText: qsTr("Name")
        maximumLength: 47
        validator: RegularExpressionValidator { regularExpression: /[\x20-\x7e]*/ }
        onAccepted: dialog.accept()
    }
}
