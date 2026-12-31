import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

ApplicationWindow {
    id: win
    width: 960
    height: 680
    minimumWidth: 680
    minimumHeight: 460
    visible: !startHidden
    title: "Qtechbryo"
    color: theme.background

    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    readonly property bool asking: help.opened || settings.opened || addressDialog.opened || rename.opened

    // The windows chats were opened in, by address.
    property var chatWindows: ({})

    function reveal() {
        win.show()
        win.raise()
        win.requestActivate()
        pane.focusField()
    }

    // Moves to the chat this many rows down the list.
    function step(rows) {
        const row = backend.chats.indexOf(backend.current) + rows
        if (row >= 0 && row < list.count)
            backend.current = backend.chats.at(row)
    }

    function detach(chat) {
        if (!chat)
            return
        if (chat.detached) {
            chatWindows[chat.address].raise()
            chatWindows[chat.address].requestActivate()
        } else {
            chatWindows[chat.address] = chatWindow.createObject(win, { chat: chat })
        }
    }

    function noticeText(notice) {
        switch (notice.code) {
        case "imported":
            return qsTr("Imported %Ln names.", "", notice.added)
                + (notice.skipped ? " " + qsTr("Skipped %Ln lines.", "", notice.skipped) : "")
        case "exported": return qsTr("Exported %Ln names.", "", notice.added)
        case "import": return qsTr("Could not import: %1").arg(notice.detail)
        case "export": return qsTr("Could not export: %1").arg(notice.detail)
        case "names": return qsTr("Could not save the names: %1").arg(notice.detail)
        case "log": return qsTr("Could not write the log: %1").arg(notice.detail)
        case "picker": return qsTr("Could not ask for a file: %1").arg(notice.detail)
        }
        return ""
    }

    Component.onCompleted: pane.focusField()
    // The listener may have been missing its permission until just now.
    onActiveChanged: if (active) backend.retryListening()

    Component { id: chatWindow; ChatWindow {} }

    Connections {
        target: backend
        function onWindowWanted() { win.reveal() }
    }

    // Most of the time a text field has the keyboard, so every shortcut takes
    // Ctrl. Closing leaves the app in the tray.
    Shortcut { sequence: "F1"; onActivated: help.opened ? help.close() : help.open() }
    Shortcut { sequence: "Ctrl+?"; onActivated: help.opened ? help.close() : help.open() }
    Shortcut { sequence: "Ctrl+Q"; onActivated: Qt.quit() }
    Shortcut { sequence: "Ctrl+W"; onActivated: win.close() }
    Shortcut { sequence: "Ctrl+N"; enabled: !win.asking; onActivated: addressDialog.open() }
    Shortcut { sequence: "Ctrl+R"; enabled: !win.asking && backend.current; onActivated: rename.ask(backend.current) }
    Shortcut { sequence: "Ctrl+O"; enabled: !win.asking; onActivated: win.detach(backend.current) }
    Shortcut { sequence: "Ctrl+Up"; enabled: !win.asking; onActivated: win.step(-1) }
    Shortcut { sequence: "Ctrl+Down"; enabled: !win.asking; onActivated: win.step(1) }
    Shortcut { sequence: "Ctrl+M"; onActivated: backend.sound = !backend.sound }
    Shortcut { sequence: "Ctrl+I"; enabled: !win.asking; onActivated: backend.importNames(qsTr("Import names")) }
    Shortcut { sequence: "Ctrl+E"; enabled: !win.asking; onActivated: backend.exportNames(qsTr("Export names")) }
    Shortcut { sequence: "Ctrl+,"; enabled: !win.asking; onActivated: settings.open() }

    Loader {
        active: backend.announcer.showing
        source: "Banner.qml"
    }

    // Right-to-left languages mirror the window; the Translator sets the
    // application's layout direction.
    Item {
        anchors.fill: parent
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        RowLayout {
            anchors.fill: parent
            spacing: 0

            Rectangle {
                Layout.preferredWidth: 280
                Layout.fillHeight: true
                color: theme.colors.lighter_background || theme.background

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: 8
                    spacing: 8

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8

                        Button {
                            id: newButton
                            Layout.fillWidth: true
                            text: qsTr("New chat")
                            highlighted: true
                            Material.roundedScale: theme.radius
                            focusPolicy: Qt.NoFocus
                            onClicked: addressDialog.open()
                            contentItem: Label {
                                text: newButton.text
                                font: newButton.font
                                color: theme.accentForeground
                                elide: Text.ElideRight
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }
                        }
                        Button {
                            Layout.fillWidth: true
                            text: qsTr("Settings")
                            flat: true
                            Material.roundedScale: theme.radius
                            focusPolicy: Qt.NoFocus
                            onClicked: settings.open()
                        }
                    }

                    ListView {
                        id: list
                        objectName: "chats"
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        spacing: 2
                        boundsBehavior: Flickable.StopAtBounds
                        model: backend.chats
                        // The selection is backend.current rather than an index,
                        // which would change under it as chats move up.
                        currentIndex: -1
                        Connections {
                            target: backend
                            function onCurrentChanged() {
                                list.positionViewAtIndex(backend.chats.indexOf(backend.current), ListView.Contain)
                            }
                        }

                        delegate: Rectangle {
                            id: row
                            required property int index
                            required property var chat
                            width: ListView.view.width
                            height: 56
                            radius: theme.radius
                            color: chat === backend.current ? theme.colors.selection : "transparent"

                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 12
                                anchors.rightMargin: 12
                                spacing: 8

                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 2

                                    Label {
                                        Layout.fillWidth: true
                                        text: row.chat.title
                                        horizontalAlignment: Text.AlignLeft
                                        textFormat: Text.PlainText
                                        elide: Text.ElideRight
                                        font.bold: row.chat.unread > 0
                                    }
                                    Label {
                                        Layout.fillWidth: true
                                        visible: text !== ""
                                        text: isNaN(row.chat.last) ? ""
                                            : translator.language && row.chat.last.toLocaleString(Qt.locale(), Locale.ShortFormat)
                                        elide: Text.ElideRight
                                        font.pixelSize: 12
                                        opacity: .7
                                    }
                                }
                                Rectangle {
                                    visible: row.chat.unread > 0
                                    Layout.preferredWidth: Math.max(22, count.implicitWidth + 12)
                                    Layout.preferredHeight: 22
                                    radius: Math.min(4, theme.radius)
                                    color: theme.accent
                                    Label {
                                        id: count
                                        anchors.centerIn: parent
                                        text: translator.language && row.chat.unread.toLocaleString(Qt.locale(), 'f', 0)
                                        color: theme.accentForeground
                                        font.pixelSize: 12
                                        font.bold: true
                                    }
                                }
                            }
                            MouseArea {
                                anchors.fill: parent
                                onClicked: {
                                    backend.current = row.chat
                                    pane.focusField()
                                }
                                onDoubleClicked: win.detach(row.chat)
                            }
                        }
                    }

                    // What's wrong, if anything is.
                    Repeater {
                        model: [
                            backend.listening === "permission" ? qsTr("Not listening for pings yet. Run this in a terminal, then come back:") : "",
                            backend.listening === "missing" ? qsTr("Not listening: qtechbryo-capture is not installed.") : "",
                            backend.listening === "stopped" ? qsTr("Not listening: the listener stopped.") : "",
                            backend.soundMissing ? qsTr("No sound: PipeWire is not running.") : "",
                            backend.speech && backend.speechMissing ? qsTr("Install espeak-ng to have messages read out.") : "",
                            backend.logFull ? qsTr("The log is full at %Ln messages. New ones are not saved.", "", backend.logLimit) : "",
                            win.noticeText(backend.notice)
                        ]
                        delegate: ColumnLayout {
                            id: problem
                            required property int index
                            required property string modelData
                            Layout.fillWidth: true
                            visible: modelData !== ""
                            spacing: 4

                            Label {
                                Layout.fillWidth: true
                                text: problem.modelData
                                textFormat: Text.PlainText
                                wrapMode: Text.Wrap
                                font.pixelSize: 12
                            }
                            TextEdit {
                                Layout.fillWidth: true
                                visible: problem.index === 0
                                text: backend.permissionCommand
                                textFormat: TextEdit.PlainText
                                wrapMode: TextEdit.WrapAnywhere
                                readOnly: true
                                selectByMouse: true
                                color: theme.accent
                                selectionColor: theme.accent
                                selectedTextColor: theme.accentForeground
                                font.family: "monospace"
                                font.pixelSize: 12
                            }
                        }
                    }
                }
            }

            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true

                ChatPane {
                    id: pane
                    anchors.fill: parent
                    chat: backend.current
                    onRenameWanted: rename.ask(backend.current)

                    Button {
                        text: qsTr("Own window")
                        flat: true
                        Material.roundedScale: theme.radius
                        focusPolicy: Qt.NoFocus
                        onClicked: win.detach(backend.current)
                    }
                }
                Label {
                    objectName: "empty"
                    anchors.centerIn: parent
                    width: parent.width - 64
                    visible: !backend.current
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                    text: qsTr("Nobody has pinged you yet. Press Ctrl+N to ping someone.")
                }
            }
        }
    }

    RenameDialog { id: rename }

    Dialog {
        id: addressDialog
        objectName: "addressDialog"
        anchors.centerIn: Overlay.overlay
        modal: true
        title: qsTr("New chat")
        Material.roundedScale: theme.radius
        // Material's own background leaves the content area see-through with a
        // custom window color.
        background: Rectangle {
            color: theme.background
            border.color: theme.colors.selection
            radius: theme.radius
        }
        footer: DialogButtons { acceptable: backend.isAddress(addressField.text) }
        onOpened: {
            addressField.clear()
            addressProblem.visible = false
            addressField.forceActiveFocus()
        }
        onAccepted: {
            backend.openAddress(addressField.text)
            pane.focusField()
        }

        ColumnLayout {
            spacing: 8
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true

            TextField {
                id: addressField
                objectName: "addressField"
                Layout.preferredWidth: 380
                placeholderText: qsTr("IPv6 address")
                onTextEdited: addressProblem.visible = false
                onAccepted: {
                    if (backend.isAddress(text))
                        addressDialog.accept()
                    else
                        addressProblem.visible = true
                }
            }
            Label {
                id: addressProblem
                objectName: "addressProblem"
                Layout.preferredWidth: 380
                visible: false
                wrapMode: Text.Wrap
                text: qsTr("That is not an IPv6 address. One on your own network ends in its interface, as in fe80::1%wlan0.")
                color: theme.colors.red
            }
        }
    }

    Popup {
        id: settings
        objectName: "settings"
        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        padding: 24
        onClosed: pane.focusField()
        background: Rectangle {
            color: theme.background
            border.color: theme.colors.selection
            radius: theme.radius
        }

        ColumnLayout {
            spacing: 8
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true

            Switch {
                objectName: "bannerSwitch"
                text: qsTr("Show messages on screen")
                checked: backend.banner
                onToggled: backend.banner = checked
            }
            Switch {
                text: qsTr("Play sounds")
                checked: backend.sound
                onToggled: backend.sound = checked
            }
            Switch {
                text: qsTr("Read messages out")
                checked: backend.speech
                onToggled: backend.speech = checked
            }
            RowLayout {
                spacing: 8
                Button {
                    text: qsTr("Import names")
                    flat: true
                    Material.roundedScale: theme.radius
                    onClicked: { settings.close(); backend.importNames(text) }
                }
                Button {
                    text: qsTr("Export names")
                    flat: true
                    Material.roundedScale: theme.radius
                    onClicked: { settings.close(); backend.exportNames(text) }
                }
            }
        }
    }

    Popup {
        id: help
        objectName: "help"
        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        padding: 24
        onClosed: pane.focusField()
        background: Rectangle {
            color: theme.background
            border.color: theme.colors.selection
            radius: theme.radius
        }

        ColumnLayout {
            spacing: 8
            // A popup is not an Item and doesn't inherit the window's
            // mirroring, so its content opts in.
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true

            Repeater {
                model: [
                    { keys: "Enter", action: qsTr("Send the message") },
                    { keys: "Ctrl+N", action: qsTr("New chat") },
                    { keys: "Ctrl+Up / Down", action: qsTr("Switch chats") },
                    { keys: "Ctrl+R", action: qsTr("Rename") },
                    { keys: "Ctrl+O", action: qsTr("Own window") },
                    { keys: "Ctrl+M", action: qsTr("Turn sounds on or off") },
                    { keys: "Ctrl+I", action: qsTr("Import names") },
                    { keys: "Ctrl+E", action: qsTr("Export names") },
                    { keys: "Ctrl+,", action: qsTr("Settings") },
                    { keys: "F1 / Ctrl+?", action: qsTr("Show or hide the shortcuts") },
                    { keys: "Ctrl+W", action: qsTr("Close the window and stay in the tray") },
                    { keys: "Ctrl+Q", action: qsTr("Quit") }
                ]
                delegate: RowLayout {
                    required property var modelData
                    spacing: 24

                    Label {
                        Layout.preferredWidth: 130
                        text: modelData.keys
                        color: theme.accent
                        font.bold: true
                    }
                    Label { text: modelData.action }
                }
            }
        }
    }
}
