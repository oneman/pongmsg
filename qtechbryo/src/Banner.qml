import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// The breaking news. It wears the colors of cable news whatever the theme, so
// it can't be mistaken for an ordinary notification.
Window {
    id: banner
    objectName: "banner"

    readonly property color red: "#c8102e"
    readonly property color navy: "#0a1f44"

    width: 1200
    height: column.implicitHeight + 8
    visible: false
    flags: Qt.FramelessWindowHint
    color: banner.red
    title: "Qtechbryo"
    LayoutMirroring.enabled: Qt.application.layoutDirection === Qt.RightToLeft
    LayoutMirroring.childrenInherit: true

    // A layer surface has to be set up before it is first shown.
    Component.onCompleted: {
        overlay.prepare(banner, 60)
        banner.visible = true
    }

    Rectangle {
        anchors.fill: parent
        anchors.topMargin: 4
        anchors.bottomMargin: 4
        color: banner.navy

        ColumnLayout {
            id: column
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            spacing: 0

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 48
                color: "white"

                RowLayout {
                    anchors.fill: parent
                    spacing: 0

                    Rectangle {
                        Layout.fillHeight: true
                        Layout.preferredWidth: breaking.implicitWidth + 40
                        color: banner.red

                        SequentialAnimation on color {
                            loops: Animation.Infinite
                            ColorAnimation { to: "#7d0a1d"; duration: 500 }
                            ColorAnimation { to: "#c8102e"; duration: 500 }
                        }
                        Label {
                            id: breaking
                            anchors.centerIn: parent
                            text: qsTr("BREAKING PING")
                            color: "white"
                            font.pixelSize: 24
                            font.weight: Font.Black
                        }
                    }
                    Label {
                        Layout.fillWidth: true
                        Layout.leftMargin: 20
                        Layout.rightMargin: 20
                        text: backend.announcer.who
                        horizontalAlignment: Text.AlignLeft
                        textFormat: Text.PlainText
                        elide: Text.ElideRight
                        color: banner.navy
                        font.pixelSize: 20
                        font.bold: true
                    }
                }
            }

            Label {
                objectName: "bannerText"
                Layout.fillWidth: true
                Layout.margins: 20
                text: backend.announcer.text
                horizontalAlignment: Text.AlignLeft
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                maximumLineCount: 4
                elide: Text.ElideRight
                color: "white"
                font.pixelSize: 34
                font.weight: Font.ExtraBold
            }
        }
    }

    MouseArea {
        anchors.fill: parent
        cursorShape: Qt.PointingHandCursor
        onClicked: backend.openAnnounced()
    }
}
