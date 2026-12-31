import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// One chat: who it is, what was said, and the field to say something back.
Item {
    id: pane

    required property var chat
    readonly property bool watching: chat !== null && Window.active
    // Buttons for things only the main window can do.
    default property alias actions: actionRow.data

    signal renameWanted()

    function focusField() { field.forceActiveFocus() }

    onWatchingChanged: if (watching) chat.markRead()
    onChatChanged: {
        field.clear()
        if (watching)
            chat.markRead()
    }

    Connections {
        target: pane.chat
        function onUnreadChanged() { if (pane.watching) pane.chat.markRead() }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 16
        spacing: 12
        visible: pane.chat !== null

        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 2

                Label {
                    objectName: "chatTitle"
                    // Said outright, or a Latin name stays on the left in Arabic.
                    horizontalAlignment: Text.AlignLeft
                    Layout.fillWidth: true
                    text: pane.chat ? pane.chat.title : ""
                    textFormat: Text.PlainText
                    elide: Text.ElideRight
                    font.pixelSize: 22
                    font.bold: true
                }
                Label {
                    Layout.fillWidth: true
                    visible: pane.chat !== null && pane.chat.name !== ""
                    text: pane.chat ? pane.chat.address : ""
                    textFormat: Text.PlainText
                    elide: Text.ElideMiddle
                    horizontalAlignment: Text.AlignLeft
                    opacity: .7
                }
            }
            Row {
                id: actionRow
                spacing: 8
            }
            Button {
                text: qsTr("Rename")
                flat: true
                Material.roundedScale: theme.radius
                focusPolicy: Qt.NoFocus
                onClicked: pane.renameWanted()
            }
        }

        // The model is newest first and the list grows from the bottom, so it
        // stays on the latest message unless someone scrolls up.
        ListView {
            id: list
            objectName: "messages"
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            spacing: 8
            verticalLayoutDirection: ListView.BottomToTop
            boundsBehavior: Flickable.StopAtBounds
            model: pane.chat ? pane.chat.messages : null
            ScrollBar.vertical: ScrollBar {}

            delegate: Item {
                id: entry
                required property string kind
                required property date time
                required property string message
                required property int pings
                readonly property bool mine: kind === "sent"
                // Reading the language renders it again after a switch.
                readonly property string when: translator.language
                                               && time.toLocaleString(Qt.locale(), Locale.ShortFormat)

                width: ListView.view.width
                height: kind === "ping" ? pingLine.implicitHeight : bubble.height

                Label {
                    id: pingLine
                    visible: entry.kind === "ping"
                    width: parent.width
                    horizontalAlignment: Text.AlignHCenter
                    text: qsTr("%Ln pings", "", entry.pings) + "  " + entry.when
                    font.pixelSize: 12
                    opacity: .7
                }

                Rectangle {
                    id: bubble
                    visible: entry.kind !== "ping"
                    anchors.left: entry.mine ? undefined : parent.left
                    anchors.right: entry.mine ? parent.right : undefined
                    width: Math.max(body.width, stamp.implicitWidth) + 24
                    height: body.height + stamp.implicitHeight + 20
                    radius: theme.radius
                    color: entry.mine ? theme.accent : "transparent"
                    border.color: entry.mine ? theme.accent : theme.colors.selection

                    // A TextEdit, so a message can be selected and copied.
                    TextEdit {
                        id: body
                        x: 12
                        y: 8
                        width: Math.min(implicitWidth, entry.width * .75)
                        text: entry.message
                        textFormat: TextEdit.PlainText
                        wrapMode: TextEdit.Wrap
                        readOnly: true
                        selectByMouse: true
                        activeFocusOnPress: false
                        font.pixelSize: 15
                        color: entry.mine ? theme.accentForeground : theme.foreground
                        selectionColor: entry.mine ? theme.accentForeground : theme.accent
                        selectedTextColor: entry.mine ? theme.accent : theme.accentForeground
                    }
                    Label {
                        id: stamp
                        x: 12
                        anchors.top: body.bottom
                        anchors.topMargin: 4
                        text: entry.when
                        font.pixelSize: 11
                        color: body.color
                        opacity: .75
                    }
                }
            }
        }

        TextField {
            id: field
            objectName: "messageField"
            Layout.fillWidth: true
            placeholderText: qsTr("Message")
            onAccepted: text = backend.send(pane.chat, text)
        }
        Label {
            objectName: "problem"
            Layout.fillWidth: true
            visible: text !== ""
            wrapMode: Text.Wrap
            textFormat: Text.PlainText
            color: theme.colors.red
            text: !pane.chat ? ""
                : pane.chat.problem === "ascii" ? qsTr("Only printable ASCII characters fit in a ping.")
                : pane.chat.problem === "send" ? qsTr("Could not send: %1").arg(pane.chat.problemDetail)
                : ""
        }
    }
}
