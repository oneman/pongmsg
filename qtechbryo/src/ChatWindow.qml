import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material

// A chat in a window of its own.
ApplicationWindow {
    id: win

    required property var chat
    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft

    // Made by the main window, but tiled beside it rather than floating over it.
    transientParent: null
    width: 640
    height: 560
    minimumWidth: 360
    minimumHeight: 320
    visible: true
    title: chat.title
    color: theme.background

    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    Component.onCompleted: {
        chat.detached = true
        pane.focusField()
    }
    onClosing: {
        chat.detached = false
        win.destroy()
    }

    Shortcut { sequence: "Ctrl+W"; onActivated: win.close() }
    Shortcut { sequence: "Ctrl+Q"; onActivated: Qt.quit() }
    Shortcut { sequence: "Ctrl+R"; onActivated: rename.ask(win.chat) }

    ChatPane {
        id: pane
        anchors.fill: parent
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true
        chat: win.chat
        onRenameWanted: rename.ask(win.chat)
    }
    RenameDialog { id: rename }
}
