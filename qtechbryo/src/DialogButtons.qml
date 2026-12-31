import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material

// OK and Cancel in the Omarchy language: Qt's own standard buttons follow the
// system's.
DialogButtonBox {
    // Whether OK can be pressed yet.
    property bool acceptable: true

    LayoutMirroring.enabled: Qt.application.layoutDirection === Qt.RightToLeft
    LayoutMirroring.childrenInherit: true
    background: null

    Button {
        text: qsTr("Cancel")
        flat: true
        Material.roundedScale: theme.radius
        DialogButtonBox.buttonRole: DialogButtonBox.RejectRole
    }
    Button {
        text: qsTr("OK")
        enabled: acceptable
        flat: true
        Material.roundedScale: theme.radius
        Material.foreground: theme.accent
        DialogButtonBox.buttonRole: DialogButtonBox.AcceptRole
    }
}
